#include "win32_services.h"

#include <shobjidl.h>
#include <wrl/client.h>

#include <cstring>
#include <exception>

HRESULT xui_win32_pick_path(HWND owner, const wchar_t* title, const wchar_t* initial_directory,
                           bool directory, wchar_t** path)
{
    if (!path) return E_POINTER;
    *path = nullptr;
    const struct ComApartment {
        HRESULT status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ~ComApartment() { if (SUCCEEDED(status)) CoUninitialize(); }
    } apartment;
    if (FAILED(apartment.status)) return apartment.status;

    using Microsoft::WRL::ComPtr;
    ComPtr<IFileOpenDialog> dialog;
    HRESULT status = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(dialog.GetAddressOf()));
    if (FAILED(status)) return status;
    FILEOPENDIALOGOPTIONS flags{};
    status = dialog->GetOptions(&flags);
    if (FAILED(status)) return status;
    flags |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST |
        (directory ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST);
    status = dialog->SetOptions(flags);
    if (FAILED(status)) return status;
    if (title) {
        status = dialog->SetTitle(title);
        if (FAILED(status)) return status;
    }
    if (initial_directory && *initial_directory) {
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(initial_directory, nullptr, IID_PPV_ARGS(folder.GetAddressOf()))))
            dialog->SetFolder(folder.Get());
    }

    status = dialog->Show(owner);
    if (status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return S_FALSE;
    if (FAILED(status)) return status;
    ComPtr<IShellItem> selected;
    status = dialog->GetResult(selected.GetAddressOf());
    if (FAILED(status)) return status;
    return selected->GetDisplayName(SIGDN_FILESYSPATH, path);
}

std::wstring xui_win32_text_crlf(std::wstring_view text)
{
    std::wstring lines;
    lines.reserve(text.size());
    for (wchar_t character : text) {
        if (character == L'\n' && (lines.empty() || lines.back() != L'\r')) lines.push_back(L'\r');
        lines.push_back(character);
    }
    return lines;
}

bool xui_win32_write_clipboard(HWND owner, const wchar_t* text)
{
    if (!owner || !text) return false;
    std::wstring lines;
    try {
        lines = xui_win32_text_crlf(text);
    } catch (const std::exception&) {
        return false;
    }
    const size_t size = (lines.size() + 1) * sizeof(wchar_t);
    const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!memory) return false;
    void* destination = GlobalLock(memory);
    if (!destination) {
        GlobalFree(memory);
        return false;
    }
    std::memcpy(destination, lines.c_str(), size);
    GlobalUnlock(memory);
    if (!OpenClipboard(owner)) {
        GlobalFree(memory);
        return false;
    }
    const bool copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
    CloseClipboard();
    if (!copied) GlobalFree(memory);
    return copied;
}
