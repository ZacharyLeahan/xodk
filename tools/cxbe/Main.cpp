// This file is part of Cxbe
// SPDX-License-Identifier: GPL-2.0-or-later

// SPDX-FileCopyrightText: 2002-2003 Aaron Robinson <caustik@caustik.com>
// SPDX-FileCopyrightText: 2019 Jannik Vogel
// SPDX-FileCopyrightText: 2021 Stefan Schmidt

#include "Common.h"
#include "Exe.h"
#include "Xbe.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

// program entry point
int main(int argc, char *argv[])
{
    char szErrorMessage[ERROR_LEN + 1] = { 0 };
    char szExeFilename[OPTION_LEN + 1] = { 0 };
    char szXbeFilename[OPTION_LEN + 1] = { 0 };
    char szDumpFilename[OPTION_LEN + 1] = { 0 };
    char szXbeTitle[OPTION_LEN + 1] = "Untitled";
    char szMode[OPTION_LEN + 1] = "retail";
    char szLogo[OPTION_LEN + 1] = "";
    char szDebugPath[OPTION_LEN + 1] = "";
    char szTitleId[OPTION_LEN + 1] = "";
    char szLimit64MB[OPTION_LEN + 1] = "yes";
    char szTitleVersion[OPTION_LEN + 1] = "";
    char szTitleImage[OPTION_LEN + 1] = "";
    char szSaveImage[OPTION_LEN + 1] = "";
    char szInsertFile[OPTION_LEN + 1] = "";
    std::vector<std::string> insertFiles;
    uint32 titleId = 0x584F0000;  // XO-000
    uint32 titleVersion = 0;
    bool bRetail;
    bool bLimit64MB;

    const char *program = argv[0];
    const char *program_desc = "CXBE EXE to XBE (win32 to Xbox) Relinker (Version: " VERSION ")";
    Option options[] = {
        { szExeFilename, NULL, "exefile" },         { szXbeFilename, "OUT", "filename" },
        { szDumpFilename, "DUMPINFO", "filename" }, { szXbeTitle, "TITLE", "title" },
        { szMode, "MODE", "{debug|retail}" },       { szLogo, "LOGO", "filename" },
        { szDebugPath, "DEBUGPATH", "path" },       { szTitleId, "TITLEID", "{XX-NNN|hex}" },
        { szLimit64MB, "LIMIT64MB", "{yes|no}" },   { szTitleVersion, "TITLEVERSION", "number" },
        { szTitleImage, "TITLEIMAGE", "filename" }, { szSaveImage, "SAVEIMAGE", "filename" },
        { szInsertFile, "INSERTFILE", "name=filename (repeatable)", &insertFiles },
        { NULL }
    };

    if(ParseOptions(argv, argc, options, szErrorMessage))
    {
        goto cleanup;
    }

    if(CompareString(szMode, "RETAIL"))
        bRetail = true;
    else if(CompareString(szMode, "DEBUG"))
        bRetail = false;
    else
    {
        strncpy(szErrorMessage, "invalid MODE", ERROR_LEN);
        goto cleanup;
    }

    // yes: the kernel keeps the title to 64 MB on a 128 MB console; no: the title may use all of it
    if(CompareString(szLimit64MB, "YES"))
        bLimit64MB = true;
    else if(CompareString(szLimit64MB, "NO"))
        bLimit64MB = false;
    else
    {
        strncpy(szErrorMessage, "invalid LIMIT64MB", ERROR_LEN);
        goto cleanup;
    }

    // a title ID is two letters and a number ("XO-001": 'X' 'O' in the high half, 1 in the low half) or eight hex digits
    if(szTitleId[0] != '\0')
    {
        char letters[2];
        unsigned int number;
        char end;
        if(sscanf(szTitleId, "%c%c-%u%c", &letters[0], &letters[1], &number, &end) == 3 && number <= 0xFFFF)
            titleId = ((uint32)(unsigned char)letters[0] << 24) | ((uint32)(unsigned char)letters[1] << 16) | number;
        else if(sscanf(szTitleId, "%x%c", &number, &end) == 1)
            titleId = number;
        else
        {
            strncpy(szErrorMessage, "invalid TITLEID", ERROR_LEN);
            goto cleanup;
        }
    }

    // a title version is a number of 32 bits, decimal or hexadecimal ("3", "0x00010002")
    if(szTitleVersion[0] != '\0')
    {
        char *end = nullptr;
        errno = 0;
        unsigned long long number = strtoull(szTitleVersion, &end, 0);
        if(errno != 0 || end == szTitleVersion || *end != '\0' || szTitleVersion[0] == '-' || number > 0xFFFFFFFFull)
        {
            strncpy(szErrorMessage, "invalid TITLEVERSION", ERROR_LEN);
            goto cleanup;
        }
        titleVersion = (uint32)number;
    }

    if(strlen(szXbeTitle) > 40)
    {
        printf("WARNING: Title too long, trimming\n");
        szXbeTitle[40] = '\0';
    }

    // verify we received the required parameters
    if(szExeFilename[0] == '\0')
    {
        ShowUsage(program, program_desc, options);
        return 1;
    }

    // if we don't have an Xbe filename, generate one from szExeFilename
    if(szXbeFilename[0] == '\0')
    {
        if(GenerateFilename(szXbeFilename, ".xbe", szExeFilename, ".exe"))
        {
            strncpy(szErrorMessage, "Unable to generate Exe Path", ERROR_LEN);
            goto cleanup;
        }
    }

    // open and convert Exe file
    {
        Exe *ExeFile = new Exe(szExeFilename);

        if(ExeFile->GetError() != 0)
        {
            strncpy(szErrorMessage, ExeFile->GetError(), ERROR_LEN);
            goto cleanup;
        }

        std::vector<uint08> logo;
        std::vector<uint08> *LogoPtr = nullptr;
        if(szLogo[0] != '\0')
        {
            logo = pgmToLogoBitmap(szLogo);
            logo = Xbe::ImageToLogoBitmap(logo);
            LogoPtr = &logo;
        }

        // files go into the Xbe as sections of their own, after the Exe's sections and never preloaded: the title
        // image and the save image (each an XPR0 file) as "$$XTIMAGE" and "$$XSIMAGE", then each INSERTFILE under the
        // name it gives ("-INSERTFILE:ca_bundle=roots.pem"), in the order they were given
        struct FileToInsert
        {
            std::string sectionName;
            std::string filename;
            std::string option;
        };
        std::vector<FileToInsert> filesToInsert;
        if(szTitleImage[0] != '\0')
            filesToInsert.push_back({ "$$XTIMAGE", szTitleImage, "TITLEIMAGE" });
        if(szSaveImage[0] != '\0')
            filesToInsert.push_back({ "$$XSIMAGE", szSaveImage, "SAVEIMAGE" });
        for(const std::string &insertFile : insertFiles)
        {
            size_t separator = insertFile.find('=');
            if(separator == std::string::npos || separator == 0 || separator > XBE_SECTION_NAME_LEN ||
               separator + 1 >= insertFile.size())
            {
                snprintf(szErrorMessage, ERROR_LEN, "invalid INSERTFILE %.100s (name=filename, a name of 1 to %d characters)",
                         insertFile.c_str(), XBE_SECTION_NAME_LEN);
                goto cleanup;
            }
            filesToInsert.push_back(
                { insertFile.substr(0, separator), insertFile.substr(separator + 1), "INSERTFILE" });
        }

        // a section is found by its name, the first of that name: none may be there twice
        for(size_t first = 0; first < filesToInsert.size(); first++)
        {
            bool taken = false;
            for(size_t second = first + 1; second < filesToInsert.size(); second++)
                taken =
                    taken || filesToInsert[first].sectionName == filesToInsert[second].sectionName;
            for(uint32 v = 0; v < ExeFile->m_Header.m_sections; v++)
                taken = taken || strncmp(filesToInsert[first].sectionName.c_str(),
                                         (const char *)ExeFile->m_SectionHeader[v].m_name, 8) == 0;
            if(taken)
            {
                snprintf(szErrorMessage, ERROR_LEN, "two sections named %.100s",
                         filesToInsert[first].sectionName.c_str());
                goto cleanup;
            }
        }

        std::vector<XbeInsertedFile> insertedFiles;
        for(const FileToInsert &file : filesToInsert)
        {
            XbeInsertedFile inserted = { file.sectionName.c_str(), {} };
            FILE *insertedFile = fopen(file.filename.c_str(), "rb");
            if(insertedFile != nullptr)
            {
                uint08 buffer[4096];
                size_t count;
                while((count = fread(buffer, 1, sizeof(buffer), insertedFile)) > 0)
                    inserted.bzData.insert(inserted.bzData.end(), buffer, buffer + count);
                fclose(insertedFile);
            }

            if(inserted.bzData.empty())
            {
                snprintf(szErrorMessage, ERROR_LEN, "Could not read the %s file %.100s",
                         file.option.c_str(), file.filename.c_str());
                goto cleanup;
            }

            insertedFiles.push_back(inserted);
        }

        Xbe *XbeFile = new Xbe(ExeFile, szXbeTitle, titleId, bRetail, LogoPtr, szDebugPath, bLimit64MB, titleVersion,
                               &insertedFiles);

        if(XbeFile->GetError() != 0)
        {
            strncpy(szErrorMessage, XbeFile->GetError(), ERROR_LEN);
            goto cleanup;
        }

        if(szDumpFilename[0] != 0)
        {
            FILE *outfile = fopen(szDumpFilename, "wt");
            XbeFile->DumpInformation(outfile);
            fclose(outfile);

            if(XbeFile->GetError() != 0)
            {
                if(XbeFile->IsFatal())
                {
                    strncpy(szErrorMessage, XbeFile->GetError(), ERROR_LEN);
                    goto cleanup;
                }
                else
                {
                    printf("DUMPINFO -> Warning: %s\n", XbeFile->GetError());
                    XbeFile->ClearError();
                }
            }
        }

        XbeFile->Export(szXbeFilename);

        if(XbeFile->GetError() != 0)
        {
            strncpy(szErrorMessage, XbeFile->GetError(), ERROR_LEN);
            goto cleanup;
        }
    }

cleanup:

    if(szErrorMessage[0] != 0)
    {
        ShowUsage(program, program_desc, options);

        printf("\n");
        printf(" *  Error : %s\n", szErrorMessage);

        return 1;
    }

    return 0;
}
