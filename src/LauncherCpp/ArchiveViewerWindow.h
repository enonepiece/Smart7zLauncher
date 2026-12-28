#pragma once

#include "../CoreCpp/CoreTypes.h"

namespace smart7z::ui
{
    int RunArchiveViewerWindow(
        const SevenZipInfo& info,
        const std::wstring& initialArchivePath);
}
