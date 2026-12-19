// SPDX-License-Identifier: GPL-3.0-or-later
// The one translation unit that defines the 7-Zip interface GUIDs (ADR-0023). 7-Zip's headers
// only declare them; MyInitGuid.h switches DEFINE_GUID to definitions for the headers included
// after it, as 7-Zip's own DllExports2.cpp does. Part of the seedarc_7zip library.
#include "Common/Common.h"

#include "Common/MyWindows.h"

#include "Common/MyInitGuid.h"

#include "7zip/Archive/IArchive.h"
#include "7zip/ICoder.h"
#include "7zip/IDecl.h"
#include "7zip/IPassword.h"
#include "7zip/IProgress.h"
#include "7zip/IStream.h"

// ArchiveExports.cpp declares this one itself (it is not in an interface header); in 7-Zip's
// DLL the same line is defined by DllExports2.cpp, which SeedArc does not build.
Z7_DEFINE_GUID(CLSID_CArchiveHandler, k_7zip_GUID_Data1, k_7zip_GUID_Data2,
               k_7zip_GUID_Data3_Common, 0x10, 0x00, 0x00, 0x01, 0x10, 0x00, 0x00, 0x00);
