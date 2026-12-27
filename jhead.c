//--------------------------------------------------------------------------
// Program to pull the information out of various types of EXIF digital
// camera files and show it in a reasonably consistent way
//
// Version 3.3.1 (iMiKED)
//
// Compiling under Windows:
//   Make sure you have Microsoft's compiler on the path, then run make.bat
//
// Dec 1999 - March 2026
//
// by Matthias Wandel   http://woodgears.ca
//--------------------------------------------------------------------------
#ifdef _WIN32
    #include <io.h>
    #include <windows.h>
#endif

#include "jhead.h"

#include <sys/stat.h>

#define JHEAD_VERSION "3.3.1 (iMiKED)"



// Bitmasks for DoModify:
#define MODIFY_ANY  1
#define READ_ANY    2
#define JPEGS_ONLY  4
#define MODIFY_JPEG 5
#define READ_JPEG   6
static int DoModify  = FALSE;

static int FilesMatched;
static int FilesProcessed;

static const char * CurrentFile;

static const char * progname;   // program name for error messages

#ifdef _WIN32
    // On my windows boxes, I grab imagemagick 7 from the source.
    #define IMAGEMAGICK_PROGNAME "magick"
#else
    // Upstream repo of my linuxe, even pi os 12, is imagemagick 6.9, which uses convert
    #define IMAGEMAGICK_PROGNAME "convert"
#endif
//--------------------------------------------------------------------------
// Command line options flags
static int TrimExif = FALSE;        // Cut off exif beyond interesting data.
static int RenameToDate = 0;        // 1=rename, 2=rename all.
static char * strftime_args = NULL; // Format for new file name.
static int Exif2FileTime  = FALSE;
       int ShowTags     = FALSE;    // Do not show raw by default.
static int Quiet        = FALSE;    // Be quiet on success (like unix programs)
       int DumpExifMap  = FALSE;
static int ShowConcise  = FALSE;
static int CreateExifSection = FALSE;
static int TrimExifTrailingZeroes = FALSE;
static char * ApplyCommand = NULL;  // Apply this command to all images.
static char * FilterModel = NULL;
static int FilterQuality = -1;
static int ProcessOnly = -1;
static int PortraitOnly = 0;
static int RenameAssociatedFiles = FALSE;
static int DeleteUnknown = FALSE;
static char * TransferFrom = NULL;
static char * CommentSaveName = NULL;
static int EditComment = FALSE;
static char *AddTag = NULL;
static char *RemoveTag = NULL;
static int AutoResize = FALSE;
static int    ExifOnly    = FALSE;  // Only do images with exif header
static time_t ExifTimeAdjust = 0;   // Timezone adjust
static time_t ExifTimeSet = 0;      // Set exif time to a value.
static char DateSet[11];
static unsigned DateSetChars = 0;
static unsigned FileTimeToExif = FALSE;

static int DeleteComments = FALSE;
static int DeleteExif = FALSE;
static int DeleteIptc = FALSE;
static int DeleteXmp = FALSE;
static int DeleteMetadata = FALSE;
static char * ThumbSaveName = NULL; // If not NULL, use this string to make up
                                    // the filename to store the thumbnail to.

static char * ThumbInsertName = NULL; // If not NULL, use this string to make up
                                    // the filename to retrieve the thumbnail from.

static int RegenThumbnail = FALSE;

static int SuppressNonFatalErrors = FALSE; // Whether or not to pint warnings on recoverable errors

static char * CommentInsertfileName = NULL; // Insert comment from this file.
static char * CommentInsertLiteral = NULL;  // Insert this comment (from command line)

static int AutoRotate = FALSE;
static int ClearRotation = FALSE;

static int ShowFileInfo = TRUE;
static int ShowFileDate = TRUE;


//--------------------------------------------------------------------------
// Error exit handler
//--------------------------------------------------------------------------
void ErrFatal(const char * msg)
{
    fprintf(stderr,"\nError : %s\n", msg);
    if (CurrentFile) fprintf(stderr,"in file '%s'\n",CurrentFile);
    exit(EXIT_FAILURE);
}

//--------------------------------------------------------------------------
// Report non fatal errors.  Now that microsoft.net modifies exif headers,
// there's corrupted ones, and there could be more in the future.
//--------------------------------------------------------------------------
void ErrNonfatal(const char * msg, int a1, int a2)
{
    if (SuppressNonFatalErrors) return;

    fprintf(stderr,"\nNonfatal Error : ");
    if (CurrentFile) fprintf(stderr,"'%s' ",CurrentFile);
    fprintf(stderr, msg, a1, a2);
    fprintf(stderr, "\n");
}

//--------------------------------------------------------------------------
// Reserve a unique scratch file next to the input for -ce and -cmd.
static void ScratchFile(const char *name, char *path)
{
    const char *slash = strrchr(name, SLASH);
    size_t prefix = slash ? (size_t)(slash-name+1) : 0;
    if (prefix + 16 >= PATH_MAX) ErrFatal("Temporary path too long");
    memcpy(path, name, prefix);
#ifdef _WIN32
    char dir[PATH_MAX+1];
    path[prefix] = 0;
    strcpy(dir, prefix ? path : ".");
    if (!GetTempFileNameA(dir, "jhd", 0, path)) ErrFatal("Cannot create temporary file");
#else
    strcpy(path+prefix, ".jhead-XXXXXX");
    int fd = mkstemp(path);
    if (fd == -1) ErrFatal("Cannot create temporary file");
    close(fd);
#endif
}

static void AppendPath(char *cmd, size_t capacity, size_t *len, const char *path)
{
    if (*len + 2*strlen(path) + 3 > capacity) ErrFatal("Command line too long");
    cmd[(*len)++] = '"';
    for (; *path; path++){
#ifdef _WIN32
        if (strchr("\"%!\r\n", *path)) ErrFatal("Unsafe character in command path");
#else
        if (strchr("\"$\x60\\", *path)) cmd[(*len)++] = '\\';
#endif
        cmd[(*len)++] = *path;
    }
    cmd[(*len)++] = '"';
    cmd[*len] = 0;
}

// Only the command template comes from the user. Quote each file substitution.
// Leave &o in a scratch file until its image data has been read successfully.
static void DoCommand(const char * FileName, int ShowIt, char *Output)
{
    const char *p;
    char cmd[PATH_MAX*4+256];
    size_t len = 0;
    for (p=ApplyCommand; *p; p++){
        if (*p == '&' && (p[1] == 'i' || p[1] == 'o')){
            p++;
            if (*p == 'o' && !*Output) ScratchFile(FileName, Output);
            AppendPath(cmd, sizeof(cmd), &len, *p == 'o' ? Output : FileName);
        }else{
            if (len+1 >= sizeof(cmd)) ErrFatal("Command line too long");
            cmd[len++] = *p;
        }
    }
    cmd[len] = 0;
    if (ShowIt) printf("Cmd:%s\n",cmd);
    fflush(stdout);
    if (system(cmd) != 0){
        if (*Output) unlink(Output);
        ErrFatal("Problem executing specified command");
    }
}

// Read only JPEG image data, keeping the metadata already in memory.
static int ReadJpegImage(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        perror(path);
        DiscardJpegData();
        return FALSE;
    }
    int ok = ReadJpegFile(file, READ_IMAGE);
    fclose(file);
    return ok;
}

//--------------------------------------------------------------------------
// check if this file should be skipped based on contents.
//--------------------------------------------------------------------------
static int CheckFileSkip(void)
{
    if (FilterQuality >= 0 && (ImageInfo.ImgTypeLoaded != IMG_TYPE_JPEG ||
                               ImageInfo.JpgQualityGuess < FilterQuality)) return TRUE;
    if (ProcessOnly >= 0 && (ImageInfo.ImgTypeLoaded != IMG_TYPE_JPEG ||
                             ImageInfo.Process != M_SOF0 + ProcessOnly)) return TRUE;
    if (PortraitOnly == 1 && ImageInfo.Width > ImageInfo.Height) return TRUE;
    if (PortraitOnly == -1 && ImageInfo.Width < ImageInfo.Height) return TRUE;

    if (FilterModel){
        // Filtering processing by camera model.
        // This feature is useful when pictures from multiple cameras are collated,
        // the its found that one of the cameras has the time set incorrectly.
        if (strstr(ImageInfo.CameraModel, FilterModel) == NULL){
            // Skip.
            return TRUE;
        }
    }

    if (ExifOnly){
        // Filtering by EXIF only.  Skip all files that have no Exif.
        if (GetImgExifSectionData(NULL) == NULL){
            return TRUE;
        }
    }

    return FALSE;
}

//--------------------------------------------------------------------------
// Substitute original name for '&i' if present in specified name.
// This to allow specifying relative names when manipulating multiple files.
//--------------------------------------------------------------------------
static void RelativeName(char * OutFileName, const char * NamePattern, const char * OrigName)
{
    // If the filename contains substring "&i", then substitute the
    // filename for that.  This gives flexibility in terms of processing
    // multiple files at a time.
    const char *subst = strstr(NamePattern, "&i");
    int written;
    if (subst){
        if (subst-NamePattern >= PATH_MAX) ErrFatal("File name pattern too long");
        written = snprintf(OutFileName, PATH_MAX+1, "%.*s%s%s",
                           (int)(subst-NamePattern), NamePattern, OrigName, subst+2);
    }else{
        written = snprintf(OutFileName, PATH_MAX+1, "%s", NamePattern);
    }
    if (written < 0 || written >= PATH_MAX) ErrFatal("File name too long");
}

//--------------------------------------------------------------------------
// Read text into a MAX_COMMENT_SIZE+1 byte buffer, including termination.
static int ReadComment(const char *path, char *text)
{
    FILE *file = fopen(path, "rb");
    if (!file) return FALSE;
    size_t size = fread(text, 1, MAX_COMMENT_SIZE+1, file);
    int ok = !ferror(file) && size <= MAX_COMMENT_SIZE && !memchr(text, 0, size);
    fclose(file);
    if (ok) text[size] = 0;
    return ok;
}

static void SaveComment(const char *path, const ImgSect_t *section)
{
    size_t size = section ? section->Size-2 : 0;
    FILE *file = fopen(path, "wb");
    if (!file) ErrFatal("Cannot open comment file for writing");
    size_t written = size ? fwrite(section->Data+2, 1, size, file) : 0;
    if (fclose(file) != 0 || written != size) ErrFatal("Cannot write comment file");
}

// Modify key=value lines without discarding unrelated text.
static void EditTags(char *text, const ImgSect_t *section)
{
    size_t used = 0;
    const char *p = section ? (const char *)section->Data+2 : "";
    const char *end = p + (section ? section->Size-2 : 0);
    size_t key = AddTag ? strcspn(AddTag, "= ") : 0;
    if ((AddTag && (!key || strpbrk(AddTag, "\r\n"))) || (RemoveTag && !*RemoveTag))
        ErrFatal("Invalid comment tag");
    while (p < end){
        const char *line = p;
        while (p < end && *p != '\n' && *p != '\r') p++;
        size_t len = p-line;
        size_t name = 0;
        while (name < len && line[name] != ' ' && line[name] != '=') name++;
        while (p < end && (*p == '\n' || *p == '\r')) p++;
        if ((RemoveTag && name == strlen(RemoveTag) && !memcmp(RemoveTag, line, name)) ||
            (AddTag && name == key && !memcmp(AddTag, line, name))) continue;
        memcpy(text+used, line, p-line);
        used += p-line;
    }
    if (AddTag){
        if (used+strlen(AddTag)+2 > MAX_COMMENT_SIZE) ErrFatal("Comment too long");
        if (used && text[used-1] != '\n') text[used++] = '\n';
        memcpy(text+used, AddTag, strlen(AddTag));
        used += strlen(AddTag);
        text[used++] = '\n';
    }
    text[used] = 0;
}

static int UpdateComment(const char *FileName)
{
    char text[MAX_COMMENT_SIZE+1], path[PATH_MAX+1];
    ImgSect_t *section = ImageInfo.ImgTypeLoaded == IMG_TYPE_JPEG ? FindJpegSection(M_COM) : NULL;
    if (CommentInsertfileName){
        RelativeName(path, CommentInsertfileName, FileName);
        if (!ReadComment(path, text)) ErrFatal("Cannot read comment as text (maximum 16000 bytes)");
    }else if (CommentInsertLiteral){
        if (strlen(CommentInsertLiteral) > MAX_COMMENT_SIZE) ErrFatal("Comment too long");
        strcpy(text, CommentInsertLiteral);
    }else{
        if (section && (section->Size-2 > MAX_COMMENT_SIZE ||
                        memchr(section->Data+2, 0, section->Size-2)))
            ErrFatal("Cannot edit a binary or oversized comment");
        if (EditComment){
            const char *editor = getenv("EDITOR");
            char command[PATH_MAX*4+32];
#ifdef _WIN32
            if (!editor || !*editor) editor = "notepad";
#else
            if (!editor || !*editor) editor = "vi";
#endif
            if (strlen(editor) > PATH_MAX) ErrFatal("EDITOR too long");
            ScratchFile(FileName, path);
            SaveComment(path, section);
            snprintf(command, sizeof(command), "%s ", editor);
            size_t len = strlen(command);
            AppendPath(command, sizeof(command), &len, path);
            fflush(stdout);
            int ok = system(command) == 0 && ReadComment(path, text);
            unlink(path);
            if (!ok) ErrFatal("Could not edit comment");
        }else{
            EditTags(text, section);
        }
        if (!section && !*text) return FALSE;
    }
    if (section && (size_t)(section->Size-2) == strlen(text) &&
        !memcmp(section->Data+2, text, strlen(text))) return FALSE;
    SetImgCommentTo(text);
    return TRUE;
}

//--------------------------------------------------------------------------
// Rotate the image and its thumbnail
//--------------------------------------------------------------------------
static int DoAutoRotate(const char * FileName, char *Output)
{
    if (ImageInfo.Orientation != 1){
        const char * Argument;
        Argument = ClearOrientation();
        if (Argument == NULL) return FALSE; // orientation tag in image, nothing changed.

        char RotateCommand[PATH_MAX*2+50];
        if (strlen(Argument) == 0){
            // Unknown orientation, but still modified.
            return TRUE; // Image is still modified.
        }
        sprintf(RotateCommand, "jpegtran -copy all -trim -%s -outfile &o &i", Argument);
        ApplyCommand = RotateCommand;
        DoCommand(FileName, FALSE, Output);
        ApplyCommand = NULL;

        // Now rotate the thumbnail, if there is one.
        if (ImageInfo.ThumbnailOffset &&
            ImageInfo.ThumbnailSize &&
            ImageInfo.ThumbnailAtEnd){
            // Must have a thumbnail that exists and is modifiable.

            char ThumbTempName_in[PATH_MAX+5];
            char ThumbTempName_out[PATH_MAX+5];

            strcpy(ThumbTempName_in, FileName);
            strcat(ThumbTempName_in, ".thi");
            strcpy(ThumbTempName_out, FileName);
            strcat(ThumbTempName_out, ".tho");
            SaveImgThumbnail(ThumbTempName_in);
            sprintf(RotateCommand,"jpegtran -copy all -trim -%s -outfile \"%s\" \"%s\"",
                Argument, ThumbTempName_out, ThumbTempName_in);

            // Disallow characters in the filenames that could be used to execute arbitrary
            // shell commands with system() below.
            if (strpbrk(FileName, "\";'&|`$")) {
                ErrNonfatal("Command has invalid characters.", 0, 0);
                unlink(ThumbTempName_in);
                return FALSE;
            }

            if (system(RotateCommand) == 0){
                // Put the thumbnail back in the header
                ReplaceImgThumbnail(ThumbTempName_out);
            }

            unlink(ThumbTempName_in);
            unlink(ThumbTempName_out);
        }
        return TRUE;
    }
    return FALSE;
}

//--------------------------------------------------------------------------
// Regenerate the thumbnail using imagemagick
//--------------------------------------------------------------------------
static int RegenerateThumbnail(const char * FileName)
{
    char ThumbnailGenCommand[PATH_MAX*2+50];
    if (ImageInfo.ThumbnailOffset == 0 || ImageInfo.ThumbnailAtEnd == FALSE){
        // There is no thumbnail, or the thumbnail is not at the end.
        return FALSE;
    }

    // Disallow characters in the filename that could be used to execute arbitrary
    // shell commands with system() below.
    if(strpbrk(FileName, "\";'&|`$")) {
        ErrNonfatal("Filename has invalid characters.", 0, 0);
        return FALSE;
    }

    // This command replaces the current image with the thumbnail. We have the image
    // loaded it RAM at this point, so we will recreate it after.
    snprintf(ThumbnailGenCommand, sizeof(ThumbnailGenCommand),
        IMAGEMAGICK_PROGNAME" \"%s\" -thumbnail %dx%d -quality 80 \"%s-t\"",
        FileName, RegenThumbnail, RegenThumbnail, FileName);

    if (system(ThumbnailGenCommand) == 0){
        // Put the thumbnail back in the header

        //Reuse command buffer for thumbnail name
        snprintf(ThumbnailGenCommand, sizeof(ThumbnailGenCommand),"%s-t",FileName);
        int replaced = ReplaceImgThumbnail(ThumbnailGenCommand);
        unlink(ThumbnailGenCommand);
        return replaced;
    }else{
        ErrFatal("Unable to run imagemagick '"IMAGEMAGICK_PROGNAME"' command");
        return FALSE;
    }
}

//--------------------------------------------------------------------------
// Set file time as exif time.
//--------------------------------------------------------------------------
void FileTimeAsString(char * TimeStr)
{
    struct tm ts;
    ts = *localtime(&ImageInfo.FileDateTime);
    strftime(TimeStr, 20, "%Y:%m:%d %H:%M:%S", &ts);
}

//--------------------------------------------------------------------------
// Do selected operations to one file at a time.
//--------------------------------------------------------------------------
static void ProcessFile(const char * FileName)
{
    int Modified = FALSE;
    char Output[PATH_MAX+1] = "";

    if (strlen(FileName) >= PATH_MAX-1){
        // Protect against buffer overruns in strcpy / strcat's on filename
        ErrFatal("filename too long");
    }

    CurrentFile = FileName;
    FilesMatched = 1;

    ResetImgfile();
    Clear_EXIF();

    // Start with an empty image information structure.
    memset(&ImageInfo, 0, sizeof(ImageInfo));
    ImageInfo.FlashUsed = -1;
    ImageInfo.MeteringMode = -1;
    ImageInfo.Whitebalance = -1;
    ImageInfo.IsColor = -1;
    ImageInfo.Process = -1;

    // Store file date/time.
    {
        struct stat st;
        if (stat(FileName, &st) >= 0){
            ImageInfo.FileDateTime = st.st_mtime;
            ImageInfo.FileSize = st.st_size;
        }else{
            ErrFatal("No such file");
        }
    }

    if ((DoModify & MODIFY_ANY) || RenameToDate || Exif2FileTime){
        if (access(FileName, 2 /*W_OK*/)){
            printf("Skipping readonly file '%s'\n",FileName);
            return;
        }
    }

    strncpy(ImageInfo.FileName, FileName, PATH_MAX);

    if (TransferFrom){
        char Source[PATH_MAX+1];
        RelativeName(Source, TransferFrom, FileName);
        if (!ReadImgFile(Source, READ_METADATA) || ImageInfo.ImgTypeLoaded != IMG_TYPE_JPEG ||
            !FindJpegSection(M_EXIF)){
            ErrFatal("Expected a JPEG with Exif as the -te source");
        }
        DiscardAllJpegSectionsButExif();
        if (!ReadJpegImage(FileName)) return;
        Modified = TRUE;
    }else if (ApplyCommand || AutoRotate || AutoResize){
        // Applying a command is special - the headers from the file have to be
        // pre-read, then the command executed, and then the image part of the file read.

        if (!ReadImgFile(FileName, READ_METADATA)) return;
        if (ImageInfo.ImgTypeLoaded != IMG_TYPE_JPEG){
            printf("This option for Jpeg files only\n");
            DiscardImgData();
            return;
        }

        if (CheckFileSkip()){
            DiscardImgData();
            return;
        }

        DiscardAllJpegSectionsButExif();

        if (AutoRotate){
            if (DoAutoRotate(FileName, Output)){
                Modified = TRUE;
            }
        }else if (AutoResize){
            // Same size/quality thresholds as jhead 3.08, with a separate output.
            unsigned longest = ImageInfo.Width > ImageInfo.Height ? ImageInfo.Width : ImageInfo.Height;
            char resize[160];
            if (longest >= 2250){
                double scale = 1800.0 / longest;
                if (scale < 0.4) scale = 0.4;
                snprintf(resize, sizeof(resize), IMAGEMAGICK_PROGNAME
                         " &i -resize %dx%d -quality 85 jpg:&o",
                         (int)(ImageInfo.Width*scale+0.5), (int)(ImageInfo.Height*scale+0.5));
            }else if (ImageInfo.JpgQualityGuess >= 93){
                strcpy(resize, IMAGEMAGICK_PROGNAME " &i -quality 86 jpg:&o");
            }else{
                if (!Quiet) printf("Skipping resize of %s\n", FileName);
                FilesProcessed++;
                DiscardImgData();
                return;
            }
            ApplyCommand = resize;
            DoCommand(FileName, !Quiet, Output);
            ApplyCommand = NULL;
            Modified = TRUE;
        }else{
            DoCommand(FileName, !Quiet, Output);
            Modified = TRUE;
        }
        int ok = ReadJpegImage(*Output ? Output : FileName);
        if (*Output) unlink(Output);
        if (!ok) return;
    }else{
        if (!ReadImgFile(FileName, DoModify ? READ_ALL : READ_METADATA)) return;
    }

    // For an external command filter the input once, never its transformed output.
    if (!ApplyCommand && !AutoRotate && !AutoResize && CheckFileSkip()){
        DiscardImgData();
        return;
    }
    if ((DeleteUnknown || EditComment || CommentSaveName || AddTag || RemoveTag) &&
        ImageInfo.ImgTypeLoaded != IMG_TYPE_JPEG){
        fprintf(stderr, "Skipping '%s': -du, -ce, -cs, -ca and -cr require a JPEG\n", FileName);
        DiscardImgData();
        return;
    }

    if (TrimExifTrailingZeroes){
        Modified |= TrimImgExifTrailingZeros();
    }

    FilesProcessed += 1; // Count files processed.

    if (ShowConcise){
        ShowConciseImageInfo();
    }else{
        if (!(DoModify) || ShowTags){
            ShowImageInfo(ShowFileInfo, ShowFileDate);

            {
                // if IPTC section is present, show it also.
                ImgSect_t * IptcSection;
                IptcSection = FindImgSection(M_IPTC);

                if (IptcSection){
                    show_IPTC(IptcSection->Data, IptcSection->Size);
                }
            }
            printf("\n");
        }
    }

    if (ThumbSaveName){
        char OutFileName[PATH_MAX+1];
        // Make a relative name.
        RelativeName(OutFileName, ThumbSaveName, FileName);

        if (SaveImgThumbnail(OutFileName)){
            printf("Created: '%s'\n", OutFileName);
        }
    }

    if (CreateExifSection){
        // Make a new minimal exif section, replacing the old one
        CreateImgExif();
        Modified = TRUE;
    }

    if (RegenThumbnail){
        if (RegenerateThumbnail(FileName)){
            Modified = TRUE;
        }
    }

    if (ThumbInsertName){
        char ThumbFileName[PATH_MAX+1];
        // Make a relative name.
        RelativeName(ThumbFileName, ThumbInsertName, FileName);

        if (ReplaceImgThumbnail(ThumbFileName)){
            Modified = TRUE;
        }
    }else if (TrimExif){
        // Deleting thumbnail is just replacing it with a null thumbnail.
        if (ReplaceImgThumbnail(NULL)){
            Modified = TRUE;
        }
    }

    if (CommentInsertfileName || CommentInsertLiteral || EditComment || AddTag || RemoveTag){
        if (UpdateComment(FileName)) Modified = TRUE;
    }

    if (CommentSaveName){
        ImgSect_t *section = FindJpegSection(M_COM);
        if (section){
            char path[PATH_MAX+1];
            RelativeName(path, CommentSaveName, FileName);
#ifdef _WIN32
            char in[PATH_MAX], out[PATH_MAX];
            if (!_fullpath(in, FileName, sizeof(in)) || !_fullpath(out, path, sizeof(out)) ||
                !_stricmp(in, out)) ErrFatal("Invalid comment output path");
#else
            struct stat in, out;
            if (!stat(FileName, &in) && !stat(path, &out) &&
                in.st_dev == out.st_dev && in.st_ino == out.st_ino)
                ErrFatal("Cannot overwrite input with comment");
#endif
            SaveComment(path, section);
        }else if (!Quiet){
            printf("File '%s' contains no comment section\n",FileName);
        }
    }

    if (ClearRotation){
        printf("clear rotation\n");
        if (ClearOrientation()){
            Modified = TRUE;
        }
    }

    if (ExifTimeAdjust || ExifTimeSet || DateSetChars || FileTimeToExif){
       uchar * Data;
       unsigned Len;
       Data = GetImgExifSectionData(&Len);
       if (Data != NULL){
            struct tm tm;
            time_t UnixTime;
            char TempBuf[50];
            int a;
            if (ExifTimeSet){
                // A time to set was specified.
                UnixTime = ExifTimeSet;
            }else{
                if (FileTimeToExif){
                    FileTimeAsString(ImageInfo.DateTime);
                }
                if (DateSetChars){
                    memcpy(ImageInfo.DateTime, DateSet, DateSetChars);
                    a = 1970;
                    sscanf(DateSet, "%d", &a);
                    if (a < 1970){
                        strcpy(TempBuf, ImageInfo.DateTime);
                        goto skip_unixtime;
                    }
                }
                // A time offset to adjust by was specified.
                if (!Exif2tm(&tm, ImageInfo.DateTime)) goto badtime;

                // Convert to unix 32 bit time value, add offset, and convert back.
                UnixTime = mktime(&tm);
                if ((int)UnixTime == -1) goto badtime;
                UnixTime += ExifTimeAdjust;
            }
            tm = *localtime(&UnixTime);

            // Print to temp buffer first to avoid putting null termination in destination.
            // snprintf() would do the trick, but not available everywhere (like FreeBSD 4.4)
            sprintf(TempBuf, "%04d:%02d:%02d %02d:%02d:%02d",
                tm.tm_year+1900, tm.tm_mon+1, tm.tm_mday,
                tm.tm_hour, tm.tm_min, tm.tm_sec);

skip_unixtime:

            for (a = 0; a < ImageInfo.numDateTimeTags; a++) {
                uchar * Pointer;
                Pointer = Data+ImageInfo.DateTimeOffsets[a];
                memcpy(Pointer, TempBuf, 19);
            }
            memcpy(ImageInfo.DateTime, TempBuf, 19);

            Modified = TRUE;
        }else{
            printf("File '%s' contains no Exif timestamp to change\n", FileName);
        }
    }
    

    if (DeleteComments){
        if (ImageInfo.Comments[0]){
            SetImgCommentTo(NULL);
            Modified = TRUE;
        }
    }
    if (DeleteExif){
        if (RemoveImgExif()) Modified = TRUE;
    }
    if (DeleteIptc){
        if (ImageInfo.ImgTypeLoaded == IMG_TYPE_JPEG){
            if (RemoveJpegSectionByType(M_IPTC)) Modified = TRUE;
        }else{
            ErrFatal("Only implemented for jpeg");
        }
    }
    if (DeleteXmp){
        if (RemoveImgXmp()) Modified = TRUE;
    }
    if (DeleteUnknown && RemoveMetadataJpegSections(TRUE)) Modified = TRUE;
    if (DeleteMetadata){
        if (RemoveMetadataImgSections()) Modified = TRUE;
    }

    if (Modified){
        char BackupName[PATH_MAX+5];
        struct stat buf;

        if (!Quiet) printf("Modified: %s\n",FileName);

        strcpy(BackupName, FileName);
        strcat(BackupName, ".t");

        // Never remove an unrelated file to make room for a backup.
        if (access(BackupName, 0) == 0 || rename(FileName, BackupName) != 0)
            ErrFatal("Cannot reserve backup file (.t). Original left in place.");

        // Write the new file.
        WriteImgFile(FileName);

        // Copy the access rights from original file
        if (stat(BackupName, &buf) == 0){
            // set Unix access rights and time to new file
            struct utimbuf mtime;
            chmod(FileName, buf.st_mode);

            mtime.actime = buf.st_mtime;
            mtime.modtime = buf.st_mtime;

            utime(FileName, &mtime);
        }

        // Now that we are done, remove original file.
        unlink(BackupName);
    }


    if (Exif2FileTime){
        // Set the file date to the date from the exif header.
        if (ImageInfo.numDateTimeTags){
            // Convert the file date to Unix time.
            struct tm tm;
            time_t UnixTime;
            struct utimbuf mtime;
          if (!Exif2tm(&tm, ImageInfo.DateTime)) goto badtime;
            UnixTime = mktime(&tm);
            if ((int)UnixTime == -1){
                goto badtime;
            }
            mtime.actime = UnixTime;
            mtime.modtime = UnixTime;

            if (utime(FileName, &mtime) != 0){
                printf("Error: Could not change time of file '%s'\n",FileName);
            }else{
                if (!Quiet) printf("File '%s' time set from Exif\n",FileName);
            }
        }else{
            printf("File '%s' contains no Exif timestamp\n", FileName);
        }
    }

    // Feature to rename image according to date and time from camera.
    // I use this feature to put images from multiple digicams in sequence.

    if (RenameToDate){
        DoFileRenaming(FileName, strftime_args, RenameAssociatedFiles);
    }
    DiscardImgData();
    return;
badtime:
    printf("Error: Time '%s': cannot convert to Unix time\n",ImageInfo.DateTime);
    DiscardImgData();
}

//--------------------------------------------------------------------------
// Command-line reference
//--------------------------------------------------------------------------
static void Usage(void)
{
    printf("jhead " JHEAD_VERSION "  |  JPEG, PNG and WebP metadata\n"
           "Based on jhead by Matthias Wandel  https://github.com/iMiKED/jhead\n\n"
           "Usage: %s [options] files...\n", progname);
    puts("With no options, display metadata. Editing options change files in place.\n"
         "Put options before file names. Quote patterns containing &i or &o.\n"
         "\nMETADATA\n"
         "  -te FILE    Copy Exif, comment, IPTC and XMP from a JPEG to JPEGs\n"
         "  -dc         Delete the image comment\n"
         "  -de         Delete Exif\n"
         "  -di         Delete IPTC (JPEG)\n"
         "  -dx         Delete XMP (JPEG, WebP)\n"
         "  -du         Remove unknown JPEG sections, keeping Exif, comment, IPTC, XMP\n"
         "  -pure       Strip metadata, including color profiles (alias -purejpg)\n"
         "  -mkexif     Replace Exif with a minimal header and timestamp\n"
         "  -zt         Trim trailing zero padding in Exif\n"
         "\nCOMMENTS\n"
         "  -ce         Edit a JPEG comment using EDITOR (default: "
#ifdef _WIN32
         "notepad)\n"
#else
         "vi)\n"
#endif
         "  -cs FILE    Save a JPEG comment to a file\n"
         "  -ci FILE    Read a text comment from a file\n"
         "  -cl TEXT    Set a literal comment\n"
         "  -ca K=V     Add or replace a JPEG comment tag\n"
         "  -cr KEY     Remove a JPEG comment tag\n"
         "              -te, -cs, -ci, -st and -rt replace &i with the input name.\n"
         "\nDATE, TIME AND FILE NAMES\n"
         "  -ft         Set file modification time from Exif\n"
         "  -dsft       Set Exif time from file modification time\n"
         "  -tf FILE    Set Exif time from another file's modification time\n"
         "  -tsYYYY:MM:DD-hh:mm:ss   Set Exif date and time\n"
         "  -dsYYYY[:MM[:DD]]        Set all or part of the Exif date\n"
         "  -ta+H[:MM[:SS]]          Shift Exif time forward, e.g. -ta+2:30\n"
         "  -ta-H[:MM[:SS]]          Shift Exif time back, e.g. -ta-1:00\n"
         "  -daNEW-OLD  Shift by the difference of YYYY:MM:DD[/hh:mm:ss] dates\n"
         "  -n[FORMAT]  Rename using Exif time or file time (default %m%d-%H%M%S).\n"
         "              Use strftime codes, %f for the stem and %03i for numbering.\n"
         "              Example: -n%Y/%Y%m%d-%H%M%S-%f creates a directory per year.\n"
         "              Extension follows the format (.jpg, .png, .webp). -nf also works."
#ifdef _WIN32
         "\n  -a          With -n, rename same-stem companion files too (Windows)"
#endif
    );
    puts("\nTHUMBNAILS AND ORIENTATION\n"
         "  -dt         Remove embedded thumbnail\n"
         "  -st FILE    Save thumbnail"
#ifndef _WIN32
         " (use - for stdout)"
#endif
         "\n  -rt FILE    Replace existing Exif thumbnail\n"
         "  -rgt[SIZE]  Regenerate thumbnail using " IMAGEMAGICK_PROGNAME " (default 160, max 400)\n"
         "  -autorot    Rotate JPEG and thumbnail using jpegtran, then reset orientation\n"
         "  -norot      Reset Exif orientation without rotating pixels\n"
         "\nSELECTION AND EXTERNAL COMMANDS\n"
         "  -model TEXT Only process camera models containing TEXT\n"
         "  -exonly     Only process files containing Exif\n"
         "  -quality N  Only process JPEGs with estimated quality at least N (0-100)\n"
         "  -proc N     Select JPEG process: 0 baseline, 1 extended, 2 progressive\n"
         "  -orp        Only process portrait or square images\n"
         "  -orl        Only process landscape or square images\n"
         "  -cmd CMD    Run a trusted shell command on each JPEG and restore metadata.\n"
         "              &i is the input, &o an optional temporary JPEG output.\n"
         "              Without &o the command must edit the input in place.\n"
         "  -ar         Resize or recompress JPEGs using " IMAGEMAGICK_PROGNAME " (target 1800 px)\n"
         "\nOUTPUT\n"
         "  -nofinfo    Hide file name, size and date in the normal report\n"
         "  -nofdate    Hide only the file date, keeping name and size\n"
         "  -c          Print one line per image\n"
         "  -v          Print detailed metadata\n"
         "  -q          Suppress routine success messages\n"
         "  -se         Suppress warnings about malformed metadata\n"
         "  -exifmap    Dump annotated Exif bytes\n"
         "  -V          Print version\n"
         "  -h, --help  Show this help"
#ifdef _WIN32
         "\n\nUse ** for recursive matching, e.g. jhead \"photos\\**\\*.jpg\"."
#endif
    );
}

//--------------------------------------------------------------------------
static time_t ParseCmdDate(char * DateSpecified)
{
    int a;
    struct tm tm;
    time_t UnixTime;

    tm.tm_wday = -1;
    tm.tm_hour = tm.tm_min = tm.tm_sec = 0;

    a = sscanf(DateSpecified, "%d:%d:%d/%d:%d:%d",
            &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
            &tm.tm_hour, &tm.tm_min, &tm.tm_sec);

    if (a != 3 && a < 5){
        // Date must be YYYY:MM:DD, YYYY:MM:DD+HH:MM
        // or YYYY:MM:DD+HH:MM:SS
        ErrFatal("Could not parse specified date");
    }
    tm.tm_isdst = -1;
    tm.tm_mon -= 1;      // Adjust for unix zero-based months
    tm.tm_year -= 1900;  // Adjust for year starting at 1900

    UnixTime = mktime(&tm);
    if (UnixTime == -1){
        ErrFatal("Specified time is invalid or out of range");
    }

    return UnixTime;
}

//--------------------------------------------------------------------------
// The main program.
//--------------------------------------------------------------------------
int main (int argc, char **argv)
{
    int argn;
    char * arg;
    progname = argv[0];

    for (argn=1;argn<argc;argn++){
        arg = argv[argn];
        if (arg[0] != '-') break; // Filenames from here on.

        // General metadata options:
        if (!strcmp(arg,"-te")){
            TransferFrom = argv[++argn];
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-du")){
            DeleteUnknown = TRUE;
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-ce")){
            EditComment = TRUE;
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-cs")){
            CommentSaveName = argv[++argn];
            DoModify |= READ_JPEG;
        }else if (!strcmp(arg,"-ca")){
            AddTag = argv[++argn];
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-cr")){
            RemoveTag = argv[++argn];
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-ar")){
            AutoResize = TRUE;
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-dc")){
            DeleteComments = TRUE;
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-de")){
            DeleteExif = TRUE;
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-di")){
            DeleteIptc = TRUE;
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-dx")){
            DeleteXmp = TRUE;
            DoModify |= MODIFY_JPEG;
        }else if (!memcmp(arg, "-pure", 5)){ // Also matches -purejpg
            DeleteMetadata = TRUE;
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-ci")){
            CommentInsertfileName = argv[++argn];
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-cl")){
            CommentInsertLiteral = argv[++argn];
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-zt")){
            TrimExifTrailingZeroes = TRUE;
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-mkexif")){
            CreateExifSection = TRUE;
            DoModify |= MODIFY_JPEG;
    // Output verbosity control
        }else if (!strcmp(arg,"-h") || !strcmp(arg,"--help")){
            Usage();
            return EXIT_SUCCESS;
        }else if (!strcmp(arg,"-v")){
            ShowTags = TRUE;
        }else if (!strcmp(arg,"-q")){
            Quiet = TRUE;
        }else if (!strcmp(arg,"-V")){
            printf("Jhead version: "JHEAD_VERSION"\n");
            exit(0);
        }else if (!strcmp(arg,"-exifmap")){
            DumpExifMap = TRUE;
        }else if (!strcmp(arg,"-se")){
            SuppressNonFatalErrors = TRUE;
        }else if (!strcmp(arg,"-c")){
            ShowConcise = TRUE;
        }else if (!strcmp(arg,"-nofinfo")){
            // Match this before -n[format] to avoid renaming the input.
            ShowFileInfo = FALSE;
        }else if (!strcmp(arg,"-nofdate")){
            ShowFileDate = 0;

    // Thumbnail manipulation options
        }else if (!strcmp(arg,"-dt")){
            TrimExif = TRUE;
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-st")){
            ThumbSaveName = argv[++argn];
            DoModify |= READ_JPEG;
        }else if (!strcmp(arg,"-rt")){
            ThumbInsertName = argv[++argn];
            DoModify |= MODIFY_JPEG;
        }else if (!memcmp(arg,"-rgt", 4)){
            RegenThumbnail = 160;
            sscanf(arg+4, "%d", &RegenThumbnail);
            if (RegenThumbnail < 1 || RegenThumbnail > 400){
                ErrFatal("Thumbnail size must be 1 to 400");
            }
            DoModify |= MODIFY_JPEG;

    // Rotation tag manipulation
        }else if (!strcmp(arg,"-autorot")){
            AutoRotate = 1;
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-norot")){
            ClearRotation = TRUE;
            DoModify |= MODIFY_JPEG;

    // Date/Time manipulation options
        }else if (!strcmp(arg,"-noinfo")){
            ErrFatal("Unknown option -noinfo. Use -nofinfo to hide file information.");
#ifdef _WIN32
        }else if (!strcmp(arg,"-a")){
            RenameAssociatedFiles = TRUE;
#endif
        }else if (!memcmp(arg,"-n",2)){
            RenameToDate = 1;
            DoModify |= READ_JPEG; // Rename doesn't modify file, so count as read action.
            arg+=2;
            if (*arg == 'f'){
                // Accept -nf, but -n does the same thing now.
                arg++;
            }
            if (*arg){
                // A strftime format string is supplied.
                strftime_args = arg;
                #ifdef _WIN32
                    SlashToNative(strftime_args);
                #endif
                //printf("strftime_args = %s\n",arg);
            }
        }else if (!strcmp(arg,"-ft")){
            Exif2FileTime = TRUE;
            DoModify |= MODIFY_ANY;
        }else if (!memcmp(arg,"-ta",3)){
            // Time adjust feature.
            int hours, minutes, seconds, n;
            minutes = seconds = 0;
            if (arg[3] != '-' && arg[3] != '+'){
                ErrFatal("Error: -ta must be followed by +/- and a time");
            }
            n = sscanf(arg+4, "%d:%d:%d", &hours, &minutes, &seconds);

            if (n < 1){
                ErrFatal("Error: -ta must be immediately followed by time");
            }
            if (ExifTimeAdjust) ErrFatal("Can only use one of -da or -ta options at once");
            ExifTimeAdjust = hours*3600 + minutes*60 + seconds;
            if (arg[3] == '-') ExifTimeAdjust = -ExifTimeAdjust;
            DoModify |= MODIFY_JPEG;
        }else if (!memcmp(arg,"-da",3)){
            // Date adjust feature (large time adjustments)
            time_t NewDate, OldDate = 0;
            char * pOldDate;
            NewDate = ParseCmdDate(arg+3);
            pOldDate = strstr(arg+1, "-");
            if (pOldDate){
                OldDate = ParseCmdDate(pOldDate+1);
            }else{
                ErrFatal("Must specify second date for -da option");
            }
            if (ExifTimeAdjust) ErrFatal("Can only use one of -da or -ta options at once");
            ExifTimeAdjust = NewDate-OldDate;
            DoModify |= MODIFY_JPEG;
        }else if (!memcmp(arg,"-dsft",5)){
            // Set Exif time from file date/toime.
            FileTimeToExif = TRUE;
            DoModify |= MODIFY_JPEG;
        }else if (!memcmp(arg,"-ds",3)){
            // Set date feature
            int a;
            // Check date validity and copy it.  Could be incompletely specified.
            strcpy(DateSet, "0000:01:01");
            for (a=0;arg[a+3] && a < sizeof(DateSet);a++){
                if (isdigit(DateSet[a])){
                    if (!isdigit(arg[a+3])){
                        a = 0;
                        break;
                    }
                }else{
                    if (arg[a+3] != ':'){
                        a=0;
                        break;
                    }
                }
                DateSet[a] = arg[a+3];
            }
            if (a < 4 || a > 10){
                ErrFatal("Date must be in format YYYY, YYYY:MM, or YYYY:MM:DD");
            }
            DateSetChars = a;
            DoModify |= MODIFY_JPEG;
        }else if (!memcmp(arg,"-ts",3)){
            // Set the exif time.
            // Time must be specified as "yyyy:mm:dd-hh:mm:ss"
            char * c;
            struct tm tm;

            c = strstr(arg+1, "-");
            if (c) *c = ' '; // Replace '-' with a space.

            if (!Exif2tm(&tm, arg+3)){
                ErrFatal("-ts option must be followed by time in format yyyy:mm:dd-hh:mm:ss\n"
                        "Example: jhead -ts2001:01:01-12:00:00 foo.jpg");
            }

            ExifTimeSet  = mktime(&tm);

            if ((int)ExifTimeSet == -1) ErrFatal("Time specified is out of range");
            DoModify |= MODIFY_JPEG;

        }else if (!memcmp(arg,"-tf",3)){
            // Set the exif time to the modification time from another file.
            struct stat stat_buf;
            if (stat(argv[++argn], &stat_buf) == 0){
                ExifTimeSet = stat_buf.st_mtime;
            }else{
                ErrFatal("Could not read file");
            }
            DoModify |= MODIFY_JPEG;

    // File matching and selection
        }else if (!strcmp(arg,"-orp")){
            PortraitOnly = 1;
        }else if (!strcmp(arg,"-orl")){
            PortraitOnly = -1;
        }else if (!strcmp(arg,"-quality") || !strcmp(arg,"-proc")){
            int quality = !strcmp(arg,"-quality");
            char *end;
            long value;
            if (++argn >= argc) ErrFatal("Missing filter value");
            value = strtol(argv[argn], &end, 10);
            if (end == argv[argn] || *end || value < 0 || value > (quality ? 100 : 2)){
                ErrFatal(quality ? "-quality requires 0 to 100" : "-proc requires 0, 1 or 2");
            }
            if (quality) FilterQuality = (int)value;
            else ProcessOnly = (int)value;
        }else if (!strcmp(arg,"-cmd")){
            if (++argn >= argc || !*argv[argn]) ErrFatal("Missing command");
            ApplyCommand = argv[argn];
            DoModify |= MODIFY_JPEG;
        }else if (!strcmp(arg,"-model")){
            if (argn+1 >= argc) ErrFatal("Missing model");
            FilterModel = argv[++argn];
        }else if (!strcmp(arg,"-exonly")){
            ExifOnly = 1;
        }else{
            printf("Argument '%s' not understood\n",arg);
            printf("Use jhead -h for list of arguments\n");
            exit(-1);
        }
        if (argn >= argc){
            // Used an extra argument - because the last argument
            // used up an extr argument.
            ErrFatal("Extra argument required");
        }
    }
    if (argn == argc){
        ErrFatal("No files to process.  Use -h for help");
    }

    if (RenameAssociatedFiles && !RenameToDate) ErrFatal("Use -a with -n");
    if ((AddTag || RemoveTag) && (EditComment || CommentInsertfileName || CommentInsertLiteral))
        ErrFatal("Cannot combine -ca or -cr with -ce, -ci or -cl");
    if (AutoResize && (TransferFrom || AutoRotate || ApplyCommand))
        ErrFatal("Cannot combine -ar with -te, -autorot or -cmd");
    if (EditComment && (CommentSaveName || CommentInsertfileName || CommentInsertLiteral))
        ErrFatal("Cannot combine -ce with -cs, -ci or -cl");
    if (TransferFrom && (FilterModel || ApplyCommand || AutoRotate))
        ErrFatal("Cannot combine -te with -model, -cmd or -autorot");
    if (ApplyCommand && AutoRotate) ErrFatal("Cannot combine -cmd with -autorot");

    if (ThumbSaveName != NULL && strcmp(ThumbSaveName, "&i") == 0){
        printf("Error: By specifying \"&i\" for the thumbail name, your original file\n"
               "       will be overwritten.  If this is what you really want,\n"
               "       specify -st \"./&i\"  to override this check\n");
        exit(0);
    }

    if (RegenThumbnail){
        if (ThumbSaveName || ThumbInsertName){
            printf("Error: Cannot regen and save or insert thumbnail in same run\n");
            exit(0);
        }
    }


    FilesProcessed = 0;
    for (;argn<argc;argn++){
        FilesMatched = FALSE;

        #ifdef _WIN32
            SlashToNative(argv[argn]);
            // Use my globbing module to do fancier wildcard expansion with recursive
            // subdirectories under Windows.
            MyGlob(argv[argn], ProcessFile);
        #else
            // Under linux, don't do any extra fancy globbing - shell globbing is
            // pretty fancy as it is - although not as good as myglob.c
            ProcessFile(argv[argn]);
        #endif

        if (!FilesMatched){
            fprintf(stderr, "Error: No files matched '%s'\n",argv[argn]);
        }
    }

    if (FilesProcessed == 0){
        return EXIT_FAILURE;
    }else{
        return EXIT_SUCCESS;
    }
}
