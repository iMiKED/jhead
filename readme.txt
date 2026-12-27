jhead 3.3.1 (iMiKED fork)
========================

Command-line metadata tools for JPEG, PNG and WebP.
Upstream: https://github.com/Matthias-Wandel/jhead (3.3, 5007491)
Fork and binaries: https://github.com/iMiKED/jhead/releases

Run jhead -h for all options. Use jhead.exe on Windows and ./jhead on Unix.
Check which copy you are using with -V. Edit operations change files in place.

    jhead -nofinfo photo.jpg       Show metadata without file name, size or date
    jhead -nofdate photo.jpg       Hide only the file date
    jhead -quality 80 -orl *.jpg   Select high-quality landscape or square JPEGs
    jhead -cs "&i.txt" *.jpg       Export JPEG comments to individual files

This fork restores JPEG header transfer (-te), unknown section removal (-du),
comment editing and export (-ce, -cs), JPEG filters (-quality, -proc, -orp,
-orl), external commands (-cmd) and companion file renaming (-a on Windows).
It also includes the older -ca, -cr and -ar shortcuts. See usage.html for details.

Use trusted commands with -cmd and EDITOR. For -autorot, install jpegtran.
For -rgt and -ar, install ImageMagick (magick on Windows, convert on Unix).
The command-line tool itself does not require either package for metadata edits.

Build with make on Linux/macOS or make.bat in a Visual Studio Developer Prompt.
To run the compatibility suite with Python 3, use
    python tests/compatibility.py jhead.exe
or
    python3 tests/compatibility.py ./jhead

Original notes by Matthias Wandel
--------------------------------

    When I first wrote Jhead back in 1999, there wasn't much software around
    for looking inside Exif headers, so I wrote jhead for that task.  Since
    then, a lot of much more sophisticated programs for looking inside Exif
    headers have been written, many with GUIs, and features that Jhead lacks.

    Seeing that Jhead does everything I need it to do, My goal is not to have
    every feature imaginable.  Rather, I want Jhead to be a small, simple,
    easy to understand program.  My goal is that if you need to understand
    Exif internals, or add Exif capability to your program, Jhead is the
    place to cut and paste code from.

    If jhead doesn't have a feature you want, look for "exiv2" or "exiftool".
    Exiftool has any feature you could imagine, but it's also 100x bigger and
    much slower (perl inside).  exiv2 is much faster and not quite as big.


Compiling:

    Windows:

    Make sure visual C compiler is on your path.  I use Microsoft visual
    C from 2022
    Run the batch file make.bat

    Linux:

    type 'make'.

	There is also a suite of regression tests in the "tests" directory.
	After compiling, from the tests directory run "runtests"
	To check the results, do "diff expected-txt results-txt"

Portability:

    Although I have never done so myself, people tell me it compiles
    under platforms as diverse as such as Mac OS-X, or NetBSD on Mac68k.
    Jhead doesn't care about the endian-ness of your CPU.

    Jhead has also made its way into various Linux distributions and ports
    trees, so you might already have it on your system without knowing.

License:

    Jhead is public domain software - that is, you can do whatever you want
    with it, and include it software that is licensed under the GNU or the
    BSD license, or whatever other license you chose, including proprietary
    closed source licenses. 

Matthias Wandel
