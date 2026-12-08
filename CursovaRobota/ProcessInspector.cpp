#include "ProcessInspector.h"
#include <psapi.h>
#include <unordered_set>
#include <algorithm>

namespace {

    // Контекст для передачі у callback-функцію EnumWindows
    struct TopLevelEnumContext {
        const ProcessInspector* inspector = nullptr;
        bool includeHidden = false;
        const std::unordered_map<HWND, std::wstring>* cachedOriginalTitles = nullptr;
        std::vector<HWND> collectedHwnds;
    };

    BOOL CALLBACK EnumTopLevelProc(HWND hwnd, LPARAM lParam) {
        auto* ctx = reinterpret_cast<TopLevelEnumContext*>(lParam);
        if (ctx == nullptr || !IsWindow(hwnd)) {
            return TRUE;
        }

        if (!ctx->includeHidden && !IsWindowVisible(hwnd)) {
            return TRUE;
        }

        ctx->collectedHwnds.push_back(hwnd);
        return TRUE;
    }

    // Контекст для EnumChildWindows — спочатку збираємо плоский список нащадків,
    // а потім розкладаємо їх по дереву відповідно до реального батька
    struct ChildEnumContext {
        std::vector<HWND> childHwnds;
    };

    BOOL CALLBACK EnumChildProc(HWND hwnd, LPARAM lParam) {
        auto* ctx = reinterpret_cast<ChildEnumContext*>(lParam);
        if (ctx != nullptr && IsWindow(hwnd)) {
            ctx->childHwnds.push_back(hwnd);
        }
        return TRUE;
    }

    // Рекурсивне складання дерева дочірніх вікон із захистом від зациклення
    void AttachChildrenRecursive(
        HWND parentHwnd,
        std::unordered_map<HWND, std::vector<ChildWindowInfo>>& groupedByParent,
        std::vector<ChildWindowInfo>& outList,
        std::unordered_set<HWND>& visited,
        int depth
    ) {
        if (depth > 16) {
            return;
        }

        auto it = groupedByParent.find(parentHwnd);
        if (it == groupedByParent.end()) {
            return;
        }

        // Забираємо вектор дітей собі, щоб уникнути зайвого копіювання
        std::vector<ChildWindowInfo> directChildren = std::move(it->second);
        groupedByParent.erase(it);

        for (auto& child : directChildren) {
            if (!visited.insert(child.hwnd).second) {
                continue;
            }
            AttachChildrenRecursive(child.hwnd, groupedByParent, child.children, visited, depth + 1);
            outList.push_back(std::move(child));
        }
    }

    // Допоміжна функція для склеювання прапорів стилю через " | "
    void AppendFlagIfSet(LONG_PTR value, LONG_PTR mask, const char* name, std::string& out) {
        if ((value & mask) == mask) {
            if (!out.empty()) {
                out += " | ";
            }
            out += name;
        }
    }

} // namespace

std::vector<WindowInfo> ProcessInspector::EnumerateTopLevelWindows(
    bool includeHidden,
    const std::unordered_map<HWND, std::wstring>* cachedOriginalTitles
) const {
    TopLevelEnumContext ctx;
    ctx.inspector = this;
    ctx.includeHidden = includeHidden;
    ctx.cachedOriginalTitles = cachedOriginalTitles;

    EnumWindows(EnumTopLevelProc, reinterpret_cast<LPARAM>(&ctx));

    std::vector<WindowInfo> result;
    result.reserve(ctx.collectedHwnds.size());

    // Кеш на один скан: у багатьох вікон однаковий PID, немає сенсу відкривати процес щоразу
    std::unordered_map<DWORD, CachedProcessInfo> procCache;

    for (HWND hwnd : ctx.collectedHwnds) {
        if (!IsWindow(hwnd)) {
            continue;
        }

        WindowInfo info;
        FillWindowRecord(hwnd, info, procCache, cachedOriginalTitles);
        result.push_back(std::move(info));
    }

    return result;
}

bool ProcessInspector::InspectSingleWindow(
    HWND hwnd,
    WindowInfo& outInfo,
    const std::unordered_map<HWND, std::wstring>* cachedOriginalTitles
) const {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }

    std::unordered_map<DWORD, CachedProcessInfo> procCache;
    FillWindowRecord(hwnd, outInfo, procCache, cachedOriginalTitles);
    return true;
}

void ProcessInspector::FillWindowRecord(
    HWND hwnd,
    WindowInfo& outInfo,
    std::unordered_map<DWORD, CachedProcessInfo>& procCache,
    const std::unordered_map<HWND, std::wstring>* cachedOriginalTitles
) const {
    outInfo = WindowInfo{};
    outInfo.hwnd = hwnd;
    outInfo.parentHwnd = GetAncestor(hwnd, GA_PARENT);

    DWORD pid = 0;
    DWORD tid = GetWindowThreadProcessId(hwnd, &pid);
    outInfo.pid = pid;
    outInfo.tid = tid;

    outInfo.currentTitle = ReadWindowTitle(hwnd);
    if (cachedOriginalTitles != nullptr) {
        auto it = cachedOriginalTitles->find(hwnd);
        if (it != cachedOriginalTitles->end()) {
            outInfo.originalTitle = it->second;
            outInfo.isTitleModified = (outInfo.currentTitle != outInfo.originalTitle);
        }
        else {
            outInfo.originalTitle = outInfo.currentTitle;
            outInfo.isTitleModified = false;
        }
    }
    else {
        outInfo.originalTitle = outInfo.currentTitle;
        outInfo.isTitleModified = false;
    }

    outInfo.className = ReadWindowClassName(hwnd);
    outInfo.style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    outInfo.exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    GetWindowRect(hwnd, &outInfo.rect);

    outInfo.isVisible = (IsWindowVisible(hwnd) != FALSE);
    outInfo.isTopMost = ((outInfo.exStyle & WS_EX_TOPMOST) != 0);
    outInfo.isMinimized = (IsIconic(hwnd) != FALSE);
    outInfo.isMaximized = (IsZoomed(hwnd) != FALSE);

    // Шукаємо відомості про процес у локальному кеші або запитуємо через WinAPI
    auto procIt = procCache.find(pid);
    if (procIt == procCache.end()) {
        CachedProcessInfo pInfo;
        QueryProcessDetails(
            pid,
            pInfo.exeName,
            pInfo.fullPath,
            pInfo.arch,
            pInfo.priorityClass,
            pInfo.accessDenied
        );
        procIt = procCache.emplace(pid, std::move(pInfo)).first;
    }

    const CachedProcessInfo& cached = procIt->second;
    outInfo.exeName = cached.exeName;
    outInfo.fullPath = cached.fullPath;
    outInfo.arch = cached.arch;
    outInfo.priorityClass = cached.priorityClass;
    outInfo.accessDenied = cached.accessDenied;

    // Одразу готуємо UTF-8 копії для інтерфейсу та швидкого фільтрування
    outInfo.originalTitleUtf8 = StrUtil::WideToUtf8(outInfo.originalTitle);
    outInfo.currentTitleUtf8 = StrUtil::WideToUtf8(outInfo.currentTitle);
    outInfo.exeNameUtf8 = StrUtil::WideToUtf8(outInfo.exeName);
    outInfo.fullPathUtf8 = StrUtil::WideToUtf8(outInfo.fullPath);
    outInfo.classNameUtf8 = StrUtil::WideToUtf8(outInfo.className);
}

std::vector<ChildWindowInfo> ProcessInspector::BuildChildWindowTree(HWND rootHwnd) const {
    if (rootHwnd == nullptr || !IsWindow(rootHwnd)) {
        return {};
    }

    ChildEnumContext ctx;
    EnumChildWindows(rootHwnd, EnumChildProc, reinterpret_cast<LPARAM>(&ctx));

    if (ctx.childHwnds.empty()) {
        return {};
    }

    std::unordered_map<HWND, std::vector<ChildWindowInfo>> groupedByParent;
    groupedByParent.reserve(ctx.childHwnds.size());

    for (HWND childHwnd : ctx.childHwnds) {
        if (!IsWindow(childHwnd)) {
            continue;
        }

        ChildWindowInfo node;
        node.hwnd = childHwnd;
        node.parentHwnd = GetAncestor(childHwnd, GA_PARENT);
        if (node.parentHwnd == nullptr) {
            node.parentHwnd = rootHwnd;
        }

        DWORD pid = 0;
        node.tid = GetWindowThreadProcessId(childHwnd, &pid);
        node.pid = pid;
        node.style = GetWindowLongPtrW(childHwnd, GWL_STYLE);
        node.exStyle = GetWindowLongPtrW(childHwnd, GWL_EXSTYLE);
        node.isVisible = (IsWindowVisible(childHwnd) != FALSE);

        if ((node.style & WS_CHILD) != 0) {
            node.controlId = static_cast<int>(GetWindowLongPtrW(childHwnd, GWLP_ID));
        }

        node.className = ReadWindowClassName(childHwnd);
        node.text = ReadChildControlText(childHwnd);
        node.classNameUtf8 = StrUtil::WideToUtf8(node.className);
        node.textUtf8 = StrUtil::WideToUtf8(node.text);

        groupedByParent[node.parentHwnd].push_back(std::move(node));
    }

    std::vector<ChildWindowInfo> tree;
    std::unordered_set<HWND> visited;
    visited.insert(rootHwnd);

    AttachChildrenRecursive(rootHwnd, groupedByParent, tree, visited, 0);

    // Якщо якісь елементи мали нестандартного батька, не губимо їх — додаємо в корінь
    for (auto& leftover : groupedByParent) {
        for (auto& orphan : leftover.second) {
            if (visited.insert(orphan.hwnd).second) {
                tree.push_back(std::move(orphan));
            }
        }
    }

    return tree;
}

bool ProcessInspector::QueryProcessDetails(
    DWORD pid,
    std::wstring& outExeName,
    std::wstring& outFullPath,
    ProcessArch& outArch,
    DWORD& outPriorityClass,
    bool& outAccessDenied
) const {
    outExeName.clear();
    outFullPath.clear();
    outArch = ProcessArch::Unknown;
    outPriorityClass = 0;
    outAccessDenied = false;

    if (pid == 0) {
        outExeName = L"System Idle";
        outAccessDenied = true;
        return false;
    }

    // PROCESS_QUERY_LIMITED_INFORMATION вистачає для шляху, архітектури і пріоритету,
    // і при цьому система пускає до набагато більшої кількості захищених процесів
    HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (hProcess == nullptr) {
        outAccessDenied = true;
        outExeName = L"<Доступ обмежено>";
        return false;
    }

    // Отримуємо повний шлях до виконуваного файлу
    wchar_t pathBuffer[1024] = {};
    DWORD pathLen = static_cast<DWORD>(sizeof(pathBuffer) / sizeof(wchar_t));
    if (QueryFullProcessImageNameW(hProcess, 0, pathBuffer, &pathLen) && pathLen > 0) {
        outFullPath.assign(pathBuffer, pathLen);
        outExeName = ExtractFileName(outFullPath);
    }
    else {
        // Резервний варіант через GetProcessImageFileNameW, якщо перший виклик не спрацював
        DWORD fallbackLen = GetProcessImageFileNameW(hProcess, pathBuffer, static_cast<DWORD>(sizeof(pathBuffer) / sizeof(wchar_t)));
        if (fallbackLen > 0) {
            outFullPath.assign(pathBuffer, fallbackLen);
            outExeName = ExtractFileName(outFullPath);
        }
        else {
            outExeName = L"<Невідомо>";
        }
    }

    outArch = DetectProcessArchitecture(hProcess);
    outPriorityClass = GetPriorityClass(hProcess);

    CloseHandle(hProcess);
    return true;
}

std::wstring ProcessInspector::GetProcessExeName(DWORD pid) const {
    std::wstring exeName;
    std::wstring fullPath;
    ProcessArch arch = ProcessArch::Unknown;
    DWORD priority = 0;
    bool denied = false;

    if (!QueryProcessDetails(pid, exeName, fullPath, arch, priority, denied)) {
        return L"unknown.exe";
    }
    return exeName;
}

std::wstring ProcessInspector::ReadWindowTitle(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return {};
    }

    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) {
        return {};
    }

    std::wstring text(static_cast<size_t>(len) + 1, L'\0');
    int copied = GetWindowTextW(hwnd, text.data(), len + 1);
    if (copied <= 0) {
        return {};
    }

    text.resize(static_cast<size_t>(copied));
    return text;
}

std::wstring ProcessInspector::ReadChildControlText(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return {};
    }

    // Спершу пробуємо звичайний швидкий спосіб
    std::wstring direct = ReadWindowTitle(hwnd);
    if (!direct.empty()) {
        return direct;
    }

    // Для дочірніх елементів чужого процесу GetWindowTextW інколи повертає порожньо,
    // тому обережно питаємо WM_GETTEXT із коротким таймаутом, щоб не зависнути на чужому вікні
    wchar_t buffer[256] = {};
    DWORD_PTR resultLen = 0;
    LRESULT ok = SendMessageTimeoutW(
        hwnd,
        WM_GETTEXT,
        static_cast<WPARAM>(sizeof(buffer) / sizeof(wchar_t)),
        reinterpret_cast<LPARAM>(buffer),
        SMTO_ABORTIFHUNG | SMTO_BLOCK,
        25,
        &resultLen
    );

    if (ok != 0 && resultLen > 0) {
        return std::wstring(buffer);
    }

    return {};
}

std::wstring ProcessInspector::ReadWindowClassName(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return {};
    }

    wchar_t classBuf[256] = {};
    int copied = GetClassNameW(hwnd, classBuf, static_cast<int>(sizeof(classBuf) / sizeof(wchar_t)));
    if (copied <= 0) {
        return {};
    }

    return std::wstring(classBuf, static_cast<size_t>(copied));
}

ProcessArch ProcessInspector::DetectProcessArchitecture(HANDLE hProcess) {
    if (hProcess == nullptr) {
        return ProcessArch::Unknown;
    }

    // Динамічно беремо IsWow64Process2 з kernel32.dll для стабільної роботи на будь-якій збірці Windows 10/11
    using IsWow64Process2Fn = BOOL(WINAPI*)(HANDLE, USHORT*, USHORT*);
    static IsWow64Process2Fn pIsWow64Process2 = reinterpret_cast<IsWow64Process2Fn>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2")
        );

    if (pIsWow64Process2 != nullptr) {
        USHORT processMachine = IMAGE_FILE_MACHINE_UNKNOWN;
        USHORT nativeMachine = IMAGE_FILE_MACHINE_UNKNOWN;

        if (pIsWow64Process2(hProcess, &processMachine, &nativeMachine)) {
            // Якщо processMachine == UNKNOWN, процес працює нативно без шару WOW64
            USHORT actualMachine = (processMachine == IMAGE_FILE_MACHINE_UNKNOWN)
                ? nativeMachine
                : processMachine;

            switch (actualMachine) {
            case IMAGE_FILE_MACHINE_I386:  return ProcessArch::X86;
            case IMAGE_FILE_MACHINE_AMD64: return ProcessArch::X64;
            case IMAGE_FILE_MACHINE_ARM64: return ProcessArch::Arm64;
            default:                       return ProcessArch::Unknown;
            }
        }
    }

    // Резервний механізм, якщо IsWow64Process2 недоступна
    BOOL isWow64 = FALSE;
    if (IsWow64Process(hProcess, &isWow64)) {
        if (isWow64) {
            return ProcessArch::X86;
        }
        SYSTEM_INFO si{};
        GetNativeSystemInfo(&si);
        if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64) {
            return ProcessArch::X64;
        }
        if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64) {
            return ProcessArch::Arm64;
        }
        if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL) {
            return ProcessArch::X86;
        }
    }

    return ProcessArch::Unknown;
}

std::wstring ProcessInspector::ExtractFileName(const std::wstring& fullPath) {
    if (fullPath.empty()) {
        return {};
    }

    size_t pos = fullPath.find_last_of(L"\\/");
    if (pos == std::wstring::npos) {
        return fullPath;
    }

    return fullPath.substr(pos + 1);
}

bool ProcessInspector::SetWindowTopMost(HWND hwnd, bool enable) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }

    HWND insertAfter = enable ? HWND_TOPMOST : HWND_NOTOPMOST;
    return SetWindowPos(
        hwnd,
        insertAfter,
        0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE
    ) != FALSE;
}

bool ProcessInspector::MinimizeWindow(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }
    return ShowWindowAsync(hwnd, SW_MINIMIZE) != FALSE;
}

bool ProcessInspector::MaximizeWindow(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }
    return ShowWindowAsync(hwnd, SW_MAXIMIZE) != FALSE;
}

bool ProcessInspector::RestoreWindow(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }
    return ShowWindowAsync(hwnd, SW_RESTORE) != FALSE;
}

bool ProcessInspector::FocusWindow(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }

    if (IsIconic(hwnd)) {
        ShowWindowAsync(hwnd, SW_RESTORE);
    }

    return SetForegroundWindow(hwnd) != FALSE;
}

bool ProcessInspector::CloseWindowGracefully(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }
    return PostMessageW(hwnd, WM_CLOSE, 0, 0) != FALSE;
}

bool ProcessInspector::TerminateWindowProcess(DWORD pid, DWORD* outErrorCode) {
    if (outErrorCode != nullptr) {
        *outErrorCode = ERROR_SUCCESS;
    }

    // Захист, щоб випадково не завершити власний процес інспектора або системний PID 0
    if (pid == 0 || pid == GetCurrentProcessId()) {
        if (outErrorCode != nullptr) {
            *outErrorCode = ERROR_ACCESS_DENIED;
        }
        return false;
    }

    HANDLE hProcess = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (hProcess == nullptr) {
        if (outErrorCode != nullptr) {
            *outErrorCode = GetLastError();
        }
        return false;
    }

    BOOL terminated = TerminateProcess(hProcess, 1);
    if (!terminated && outErrorCode != nullptr) {
        *outErrorCode = GetLastError();
    }

    CloseHandle(hProcess);
    return terminated != FALSE;
}

bool ProcessInspector::DrawHighlightFrame(HWND hwnd, RECT* outDrawnRect, int borderThickness) {
    if (hwnd == nullptr || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd)) {
        return false;
    }

    RECT rect{};
    if (!GetWindowRect(hwnd, &rect)) {
        return false;
    }

    if (rect.right <= rect.left || rect.bottom <= rect.top) {
        return false;
    }

    if (borderThickness < 1) {
        borderThickness = 4;
    }

    // Беремо контекст усього робочого столу через GetWindowDC(nullptr),
    // щоб рамка стабільно малювалася поверх DWM-композиції Windows 10/11
    HDC hdc = GetWindowDC(nullptr);
    if (hdc == nullptr) {
        return false;
    }

    HPEN redPen = CreatePen(PS_SOLID, borderThickness, RGB(235, 35, 35));
    HGDIOBJ oldPen = SelectObject(hdc, redPen);
    HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));

    // Зміщуємо координати всередину на половину товщини пера, щоб не вилізти за межі rect
    int offset = borderThickness / 2;
    Rectangle(
        hdc,
        rect.left + offset,
        rect.top + offset,
        rect.right - offset,
        rect.bottom - offset
    );

    SelectObject(hdc, oldBrush);
    SelectObject(hdc, oldPen);
    DeleteObject(redPen);
    ReleaseDC(nullptr, hdc);

    if (outDrawnRect != nullptr) {
        *outDrawnRect = rect;
    }

    return true;
}

void ProcessInspector::ClearHighlightFrame(const RECT& rect, HWND hwnd) {
    if (rect.right <= rect.left || rect.bottom <= rect.top) {
        return;
    }

    // Трохи розширюємо прямокутник, щоб напевно перемалювати краї рамки без артефактів
    RECT dirty = rect;
    InflateRect(&dirty, 8, 8);

    RedrawWindow(
        nullptr,
        &dirty,
        nullptr,
        RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW
    );

    if (hwnd != nullptr && IsWindow(hwnd)) {
        RedrawWindow(
            hwnd,
            nullptr,
            nullptr,
            RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN
        );
    }
}

std::string ProcessInspector::DecodeWindowStyles(LONG_PTR style) {
    std::string flags;

    AppendFlagIfSet(style, WS_POPUP, "WS_POPUP", flags);
    AppendFlagIfSet(style, WS_CHILD, "WS_CHILD", flags);
    AppendFlagIfSet(style, WS_VISIBLE, "WS_VISIBLE", flags);
    AppendFlagIfSet(style, WS_DISABLED, "WS_DISABLED", flags);
    AppendFlagIfSet(style, WS_MINIMIZE, "WS_MINIMIZE", flags);
    AppendFlagIfSet(style, WS_MAXIMIZE, "WS_MAXIMIZE", flags);
    AppendFlagIfSet(style, WS_CLIPSIBLINGS, "WS_CLIPSIBLINGS", flags);
    AppendFlagIfSet(style, WS_CLIPCHILDREN, "WS_CLIPCHILDREN", flags);
    AppendFlagIfSet(style, WS_CAPTION, "WS_CAPTION", flags);
    AppendFlagIfSet(style, WS_SYSMENU, "WS_SYSMENU", flags);
    AppendFlagIfSet(style, WS_THICKFRAME, "WS_THICKFRAME", flags);
    AppendFlagIfSet(style, WS_MINIMIZEBOX, "WS_MINIMIZEBOX", flags);
    AppendFlagIfSet(style, WS_MAXIMIZEBOX, "WS_MAXIMIZEBOX", flags);
    AppendFlagIfSet(style, WS_VSCROLL, "WS_VSCROLL", flags);
    AppendFlagIfSet(style, WS_HSCROLL, "WS_HSCROLL", flags);

    if (flags.empty()) {
        return "WS_OVERLAPPED (0x00000000)";
    }

    return flags;
}

std::string ProcessInspector::DecodeWindowExStyles(LONG_PTR exStyle) {
    std::string flags;

    AppendFlagIfSet(exStyle, WS_EX_TOPMOST, "WS_EX_TOPMOST", flags);
    AppendFlagIfSet(exStyle, WS_EX_APPWINDOW, "WS_EX_APPWINDOW", flags);
    AppendFlagIfSet(exStyle, WS_EX_TOOLWINDOW, "WS_EX_TOOLWINDOW", flags);
    AppendFlagIfSet(exStyle, WS_EX_LAYERED, "WS_EX_LAYERED", flags);
    AppendFlagIfSet(exStyle, WS_EX_TRANSPARENT, "WS_EX_TRANSPARENT", flags);
    AppendFlagIfSet(exStyle, WS_EX_NOACTIVATE, "WS_EX_NOACTIVATE", flags);
    AppendFlagIfSet(exStyle, WS_EX_WINDOWEDGE, "WS_EX_WINDOWEDGE", flags);
    AppendFlagIfSet(exStyle, WS_EX_CLIENTEDGE, "WS_EX_CLIENTEDGE", flags);
    AppendFlagIfSet(exStyle, WS_EX_ACCEPTFILES, "WS_EX_ACCEPTFILES", flags);
    AppendFlagIfSet(exStyle, WS_EX_CONTROLPARENT, "WS_EX_CONTROLPARENT", flags);
    AppendFlagIfSet(exStyle, WS_EX_NOREDIRECTIONBITMAP, "WS_EX_NOREDIRECTIONBITMAP", flags);

    if (flags.empty()) {
        return "Немає (0x00000000)";
    }

    return flags;
}