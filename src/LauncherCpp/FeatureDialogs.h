#pragma once

#include "../CoreCpp/CoreTypes.h"

namespace smart7z::ui
{
    std::wstring ShowCreateArchiveDialog(
        HWND owner,
        const SevenZipInfo& info,
        const std::vector<std::wstring>& initialSources);

    void ShowPasswordManagerDialog(HWND owner);

    void ShowFileAssociationDialog(HWND owner);

    void ShowTextViewerDialog(HWND owner, const std::wstring& title, const std::wstring& text);
}
