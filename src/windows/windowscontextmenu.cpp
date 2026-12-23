/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "windowscontextmenu.h"

#ifdef Q_OS_WIN
#undef NOSHELL
#include <QAbstractNativeEventFilter>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QWidget>
#include <ShlObj.h>
#include <Windows.h>
#include <memory>
#include <shellapi.h>
#include <type_traits>
#include <vector>
#include <windowsx.h>

namespace {
struct PidlDeleter {
    void operator()(ITEMIDLIST *pidl) const { CoTaskMemFree(pidl); }
};
using Pidl = std::unique_ptr<ITEMIDLIST, PidlDeleter>;

struct ComRelease {
    template<class T> void operator()(T *object) const { if (object) object->Release(); }
};
template<class T> using ComPtr = std::unique_ptr<T, ComRelease>;

struct MenuDeleter {
    void operator()(std::remove_pointer_t<HMENU> *menu) const { if (menu) DestroyMenu(menu); }
};
using ShellMenu = std::unique_ptr<std::remove_pointer_t<HMENU>, MenuDeleter>;

struct ApartmentGuard {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~ApartmentGuard() { if (SUCCEEDED(result)) CoUninitialize(); }
    bool usable() const { return SUCCEEDED(result) || result == RPC_E_CHANGED_MODE; }
};

struct ShellMenuResources {
    std::vector<Pidl> absolutePidls;
    std::vector<PCUITEMID_CHILD> children;
    ComPtr<IShellFolder> parent;
    Pidl parentPidl;
    ComPtr<IContextMenu> context;
    ShellMenu menu;
};

constexpr UINT idFirst = 1;
constexpr UINT idLast = 0x6fff;

Pidl parsePath(const QString &path)
{
    const std::wstring nativePath = QDir::toNativeSeparators(path).toStdWString();
    PIDLIST_ABSOLUTE pidl = nullptr;
    const HRESULT result = SHParseDisplayName(nativePath.c_str(), nullptr, &pidl, 0, nullptr);
    return SUCCEEDED(result) ? Pidl(pidl) : Pidl();
}

bool queryMenu(ShellMenuResources &resources)
{
    resources.menu.reset(CreatePopupMenu());
    return resources.menu && SUCCEEDED(resources.context->QueryContextMenu(resources.menu.get(), 0, idFirst, idLast, CMF_NORMAL))
        && GetMenuItemCount(resources.menu.get()) > 0;
}

bool prepareItemMenu(const QStringList &paths, HWND owner, ShellMenuResources &resources)
{
    if (paths.isEmpty()) return false;
    resources.absolutePidls.reserve(size_t(paths.size()));
    resources.children.reserve(size_t(paths.size()));

    for (const QString &path : paths) {
        Pidl pidl = parsePath(path);
        if (!pidl)
            return false;
        const auto fullPidl = pidl.get();
        resources.absolutePidls.push_back(std::move(pidl));

        IShellFolder *candidateFolder = nullptr;
        PCUITEMID_CHILD child = nullptr;
        const HRESULT bindResult = SHBindToParent(fullPidl, IID_PPV_ARGS(&candidateFolder), &child);
        if (FAILED(bindResult)) return false;
        ComPtr<IShellFolder> candidate(candidateFolder);

        Pidl candidateParent(ILCloneFull(fullPidl));
        if (!candidateParent || !ILRemoveLastID(candidateParent.get())) return false;
        if (!resources.parent) {
            resources.parent = std::move(candidate);
            resources.parentPidl = std::move(candidateParent);
        } else if (!ILIsEqual(resources.parentPidl.get(), candidateParent.get())) {
            return false;
        }
        resources.children.push_back(child);
    }

    IContextMenu *rawContext = nullptr;
    const HRESULT objectResult = resources.parent->GetUIObjectOf(owner, UINT(resources.children.size()), resources.children.data(),
                                                IID_IContextMenu, nullptr, reinterpret_cast<void **>(&rawContext));
    if (FAILED(objectResult)) return false;
    resources.context.reset(rawContext);
    return queryMenu(resources);
}

bool prepareBackgroundMenu(const QString &directory, HWND owner, ShellMenuResources &resources)
{
    if (!QFileInfo(directory).isDir())
        return false;

    resources.parentPidl = parsePath(directory);
    if (!resources.parentPidl)
        return false;

    IShellFolder *folder = nullptr;
    const HRESULT bindResult = SHBindToObject(nullptr, resources.parentPidl.get(), nullptr, IID_PPV_ARGS(&folder));
    if (FAILED(bindResult))
        return false;
    resources.parent.reset(folder);

    IContextMenu *context = nullptr;
    const HRESULT objectResult = resources.parent->CreateViewObject(owner, IID_PPV_ARGS(&context));
    if (FAILED(objectResult))
        return false;
    resources.context.reset(context);
    return queryMenu(resources);
}

class ShellMenuEventFilter final : public QAbstractNativeEventFilter {
public:
    ShellMenuEventFilter(IContextMenu *menu, HWND owner)
        : m_owner(owner)
    {
        menu->QueryInterface(IID_PPV_ARGS(&m_v3));
        if (!m_v3) menu->QueryInterface(IID_PPV_ARGS(&m_v2));
    }
    ~ShellMenuEventFilter() override
    {
        if (m_v3) m_v3->Release();
        if (m_v2) m_v2->Release();
    }
    bool nativeEventFilter(const QByteArray &, void *message, qintptr *result) override
    {
        auto *msg = static_cast<MSG *>(message);
        if (!msg || msg->hwnd != m_owner || !result) return false;
        if (msg->message != WM_INITMENUPOPUP && msg->message != WM_DRAWITEM &&
            msg->message != WM_MEASUREITEM && msg->message != WM_MENUCHAR) return false;

        LRESULT handled = 0;
        const HRESULT hr = m_v3 ? m_v3->HandleMenuMsg2(msg->message, msg->wParam, msg->lParam, &handled)
                               : (m_v2 ? m_v2->HandleMenuMsg(msg->message, msg->wParam, msg->lParam) : E_NOINTERFACE);
        if (FAILED(hr)) return false;
        *result = qintptr(handled);
        return true;
    }

private:
    HWND m_owner;
    IContextMenu2 *m_v2 = nullptr;
    IContextMenu3 *m_v3 = nullptr;
};

template<class PrepareMenu>
bool inspectMenu(PrepareMenu prepare, int *itemCount)
{
    if (!itemCount) return false;
    *itemCount = 0;
    ApartmentGuard apartment;
    if (!apartment.usable()) return false;
    ShellMenuResources resources;
    if (!prepare(nullptr, resources))
        return false;
    *itemCount = GetMenuItemCount(resources.menu.get());
    return true;
}

template<class PrepareMenu>
bool showMenu(PrepareMenu prepare, QWidget *owner)
{
    if (!owner) return false;
    const DWORD pos = GetMessagePos();
    const POINT point{GET_X_LPARAM(pos), GET_Y_LPARAM(pos)};
    ApartmentGuard apartment;
    if (!apartment.usable()) return false;
    const HWND hwnd = reinterpret_cast<HWND>(owner->winId());
    ShellMenuResources resources;
    if (!prepare(hwnd, resources))
        return false;

    ShellMenuEventFilter shellEvents(resources.context.get(), hwnd);
    QCoreApplication::instance()->installNativeEventFilter(&shellEvents);
    const UINT command = TrackPopupMenuEx(resources.menu.get(), TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                          point.x, point.y, hwnd, nullptr);
    QCoreApplication::instance()->removeNativeEventFilter(&shellEvents);
    if (!command) return true; // User cancelled.

    CMINVOKECOMMANDINFOEX info{};
    info.cbSize = sizeof(info);
    info.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
    info.hwnd = hwnd;
    info.lpVerb = MAKEINTRESOURCEA(command - idFirst);
    info.lpVerbW = MAKEINTRESOURCEW(command - idFirst);
    info.nShow = SW_SHOWNORMAL;
    info.ptInvoke = point;
    const HRESULT invoked = resources.context->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&info));
    if (FAILED(invoked)) {
        qWarning("Windows shell context menu command failed with HRESULT 0x%08lx", static_cast<unsigned long>(invoked));
    }
    return true;
}
}

bool WindowsContextMenu::inspect(const QStringList &paths, int *itemCount)
{
    return inspectMenu(
        [&paths](HWND owner, ShellMenuResources &resources) {
            return prepareItemMenu(paths, owner, resources);
        },
        itemCount);
}

bool WindowsContextMenu::inspectBackground(const QString &directory, int *itemCount)
{
    return inspectMenu(
        [&directory](HWND owner, ShellMenuResources &resources) {
            return prepareBackgroundMenu(directory, owner, resources);
        },
        itemCount);
}

bool WindowsContextMenu::show(const QStringList &paths, QWidget *owner)
{
    return showMenu(
        [&paths](HWND hwnd, ShellMenuResources &resources) {
            return prepareItemMenu(paths, hwnd, resources);
        },
        owner);
}

bool WindowsContextMenu::showBackground(const QString &directory, QWidget *owner)
{
    return showMenu(
        [&directory](HWND hwnd, ShellMenuResources &resources) {
            return prepareBackgroundMenu(directory, hwnd, resources);
        },
        owner);
}
#else
bool WindowsContextMenu::inspect(const QStringList &, int *itemCount)
{
    if (itemCount) *itemCount = 0;
    return false;
}
bool WindowsContextMenu::inspectBackground(const QString &, int *itemCount)
{
    if (itemCount)
        *itemCount = 0;
    return false;
}
bool WindowsContextMenu::show(const QStringList &, QWidget *) { return false; }
bool WindowsContextMenu::showBackground(const QString &, QWidget *)
{
    return false;
}
#endif
