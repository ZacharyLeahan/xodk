# cxbe

Turns a linked EXE into an XBE. GPL-2.0-or-later (`LICENSES/GPL-2.0.txt`); the authors are in each file's
SPDX-FileCopyrightText lines.

`-TITLEIMAGE:file` and `-SAVEIMAGE:file` put a file (a texture in an XPR0 container) into the XBE as the section
`$$XTIMAGE` or `$$XSIMAGE`, after the EXE's sections: flagged inserted file, not preloaded. `-INSERTFILE:NAME=file`,
which may be given several times, does the same with any file under the section name NAME (at most 15 characters).

Build: `c++ -O2 -o cxbe *.cpp`
