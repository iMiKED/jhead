"""Run using python tests/compatibility.py <jhead>. Edits only temporary copies."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

EXE = Path(sys.argv.pop(1)).resolve()
TESTS = Path(__file__).resolve().parent
PHOTOS = TESTS / "normal-digicams"
WIN = os.name == "nt"
PYTHON = "python" if WIN else "python3"


def scan(path):
    # The fixture can contain a JPEG thumbnail before the main scan.
    return path.read_bytes().rsplit(b"\xff\xda", 1)[1]


class Compatibility(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.photo = self.folder / "IMG 0012.jpg"
        shutil.copyfile(PHOTOS / "3dmsc.jpg", self.photo)
        self.env = os.environ.copy()
        self.env["PATH"] = str(Path(sys.executable).parent) + os.pathsep + self.env["PATH"]

    def invoke(self, *args, ok=True):
        result = subprocess.run([EXE, *args], cwd=self.folder, env=self.env,
                                capture_output=True, timeout=15)
        self.assertEqual(result.returncode == 0, ok, (args, result.stdout, result.stderr))
        return result.stdout.replace(b"\r\n", b"\n")

    def test_help(self):
        help_text = self.invoke("-h")
        self.assertEqual(help_text, self.invoke("--help"))
        for option in "-nofinfo -nofdate -te -du -ce -cs -cmd -quality -orp -orl -proc -ca -cr -ar".split():
            self.assertIn(b"  " + option.encode() + b" ", help_text)
        self.assertEqual(b"  -a " in help_text, WIN)
        self.assertIn(b"3.3.1", self.invoke("-V"))

    def test_reports_preserve_name_and_bytes(self):
        photos = list(PHOTOS.glob("*.jpg")) + [TESTS / "pngfiles/from_photo.png",
                                               TESTS / "webpfiles/from_iphone.webp"]
        for src in photos:
            with self.subTest(src=src.name):
                name = "sample" + src.suffix
                path = self.folder / name
                shutil.copyfile(src, path)
                full = self.invoke(name).splitlines()
                self.assertTrue(full[0].startswith(b"File name "))
                self.assertTrue(full[1].startswith(b"File size "))
                self.assertTrue(full[2].startswith(b"File date "))
                self.assertEqual(self.invoke("-nofdate", name).splitlines(), full[:2]+full[3:])
                for flags in [("-nofinfo",), ("-nofdate", "-nofinfo"), ("-nofinfo", "-nofdate")]:
                    self.assertEqual(self.invoke(*flags, name).splitlines(), full[3:])
                self.assertEqual(src.read_bytes(), path.read_bytes())
        self.invoke("-noinfo", self.photo.name, ok=False)
        self.assertTrue(self.photo.exists())

    def test_png_webp_metadata(self):
        for src in (TESTS / "pngfiles/from_photo.png", TESTS / "webpfiles/from_iphone.webp"):
            shutil.copyfile(src, self.folder / src.name)
            before = self.invoke("-nofinfo", src.name)
            self.assertIn(b"iPhone 13 mini", before)
            self.invoke("-ta+1:00", src.name)
            self.assertNotEqual(before, self.invoke("-nofinfo", src.name))
            self.invoke("-pure", src.name)
            cleaned = self.invoke("-nofinfo", src.name)
            self.assertNotIn(b"Camera model", cleaned)
            self.assertNotIn(b"Date/Time", cleaned)
            self.assertIn(b"Resolution", cleaned)

    def test_selection(self):
        shutil.copyfile(PHOTOS / "S40.jpg", self.folder / "portrait.jpg")
        for flags, first, second in [(("-quality", "51"), False, True),
                                     (("-quality", "50"), True, True),
                                     (("-orp",), False, True), (("-orl",), True, False),
                                     (("-proc", "0"), True, True), (("-proc", "2"), False, False)]:
            report = self.invoke(*flags, self.photo.name, "portrait.jpg", ok=first or second)
            self.assertEqual(b"IMG 0012.jpg" in report, first)
            self.assertEqual(b"portrait.jpg" in report, second)
        self.invoke("-quality", "101", self.photo.name, ok=False)
        self.invoke("-proc", "invalid", self.photo.name, ok=False)
        self.invoke("-orp", "-cl", "selected", self.photo.name, "portrait.jpg")
        self.assertEqual(self.photo.read_bytes(), (PHOTOS / "3dmsc.jpg").read_bytes())
        self.assertIn(b"selected", self.invoke("portrait.jpg"))

    def test_transfer(self):
        name = self.photo.name
        src = self.folder / ("src-" + name)
        shutil.copyfile(PHOTOS / "S40.jpg", src)
        self.invoke("-cl", "source comment", src.name)
        old_scan = scan(self.photo)
        self.invoke("-te", "src-&i", name)
        report = self.invoke("-nofinfo", name)
        self.assertIn(b"PowerShot S40", report)
        self.assertIn(b"source comment", report)
        self.assertEqual(scan(self.photo), old_scan)
        saved = self.photo.read_bytes()
        self.invoke("-te", PHOTOS / "no-exif.jpg", name, ok=False)
        self.assertEqual(self.photo.read_bytes(), saved)
        shutil.copyfile(TESTS / "pngfiles/from_photo.png", self.folder / "sample.png")
        self.invoke("-te", src.name, "sample.png", ok=False)
        self.assertEqual((self.folder / "sample.png").read_bytes(),
                         (TESTS / "pngfiles/from_photo.png").read_bytes())

    def test_unknown_sections(self):
        def segment(marker, data):
            return bytes([255, marker]) + (len(data)+2).to_bytes(2, "big") + data
        extra = segment(0xe3, b"application-private-data")
        known = [segment(0xfe, b"jpeg comment"), segment(0xed, b"iptc-test"),
                 segment(0xe1, b"http://ns.adobe.com/xap/1.0/\0<x/>")]
        data = self.photo.read_bytes()
        self.photo.write_bytes(data[:2]+extra+b"".join(known)+data[2:])
        self.invoke("-du", self.photo.name)
        cleaned = self.photo.read_bytes()
        self.assertNotIn(extra, cleaned)
        for tag in known + [b"Exif\0\0"]:
            self.assertIn(tag, cleaned)
        self.invoke("-purejpg", self.photo.name)
        for tag in known + [b"Exif\0\0"]:
            self.assertNotIn(tag, self.photo.read_bytes())
        self.assertEqual(scan(self.photo), scan(PHOTOS / "3dmsc.jpg"))

    def test_comments(self):
        name = self.photo.name
        text = "first line\nsecond line\n".encode()
        (self.folder / "input.txt").write_bytes(text)
        self.invoke("-ci", "input.txt", "-cs", "&i.txt", name)
        self.assertEqual((self.folder / (name + ".txt")).read_bytes(), text)
        original = self.photo.read_bytes()
        self.invoke("-cs", "&i", name, ok=False)
        self.invoke("-ci", "missing.txt", name, ok=False)
        self.assertEqual(self.photo.read_bytes(), original)
        (self.folder / "editor.py").write_text(
            "from pathlib import Path\nimport sys\np=Path(sys.argv[1])\n"
            "p.write_bytes(p.read_bytes()+b'edited')\n")
        self.env["EDITOR"] = PYTHON + " editor.py"
        self.invoke("-ce", name)
        self.invoke("-cs", "out.txt", name)
        self.assertEqual((self.folder / "out.txt").read_bytes(), text+b"edited")
        self.invoke("-ca", "author=one", name)
        self.invoke("-ca", "author=two", name)
        self.assertIn(b"author=two", self.invoke(name))
        self.assertNotIn(b"author=one", self.invoke(name))
        self.invoke("-cr", "author", name)
        report = self.invoke(name)
        self.assertNotIn(b"author=", report)
        self.assertIn(b"edited", report)

    def test_external_command(self):
        name = self.photo.name
        shutil.copyfile(PHOTOS / "no-exif.jpg", self.folder / "pixels.jpg")
        (self.folder / "convert.py").write_text(
            "import shutil, sys\nfrom pathlib import Path\n"
            "assert Path(sys.argv[1]).name == 'IMG 0012.jpg'\n"
            "shutil.copyfile('pixels.jpg', sys.argv[-1])\n")
        self.invoke("-cl", "preserved", name)
        for cmd in ["convert.py &i &o", "convert.py &i"]:
            self.invoke("-cmd", PYTHON + " " + cmd, name)
            self.assertEqual(scan(self.photo), scan(PHOTOS / "no-exif.jpg"))
            report = self.invoke(name)
            self.assertIn(b"3MDSC", report)
            self.assertIn(b"preserved", report)
        before = self.photo.read_bytes()
        (self.folder / "invalid.py").write_text("import sys\nopen(sys.argv[1], 'wb').write(b'bad')\n")
        self.invoke("-cmd", PYTHON + " invalid.py &o", name, ok=False)
        self.assertEqual(self.photo.read_bytes(), before)
        self.assertEqual(sorted(p.name for p in self.folder.iterdir()),
                         sorted([name, "pixels.jpg", "convert.py", "invalid.py"]))

    def test_rename(self):
        args = []
        if WIN:
            args.append("-a")
            self.photo.with_suffix(".raw").write_bytes(b"raw")
            (self.folder / "IMG 0012.other.txt").write_bytes(b"unrelated")
        self.invoke(*args, "-n%Y-new", self.photo.name)
        self.assertTrue((self.folder / "2004-new.jpg").exists())
        if WIN:
            self.assertEqual((self.folder / "2004-new.raw").read_bytes(), b"raw")
            self.assertTrue((self.folder / "IMG 0012.other.txt").exists())

    def test_auto_resize_skips_small_jpeg(self):
        original = self.photo.read_bytes()
        self.invoke("-ar", self.photo.name)
        self.assertEqual(original, self.photo.read_bytes())


if __name__ == "__main__":
    unittest.main(verbosity=2)
