#pragma once

#include "WindowData.h"
#include <unordered_map>
#include <vector>
#include <string>

// Модуль збору інформації про вікна/процеси та виконання базових дій над ними через WinAPI
class ProcessInspector {
public:
    ProcessInspector() = default;

    // Зібрати список усіх вікон верхнього рівня.
    // Якщо передати карту cachedOriginalTitles із TitleHookManager,
    // у кожній картці вікна одразу проставиться його справжній вихідний заголовок.
    std::vector<WindowInfo> EnumerateTopLevelWindows(
        bool includeHidden = false,
        const std::unordered_map<HWND, std::wstring>* cachedOriginalTitles = nullptr
    ) const;

    // Отримати повні дані по одному конкретному вікну
    bool InspectSingleWindow(
        HWND hwnd,
        WindowInfo& outInfo,
        const std::unordered_map<HWND, std::wstring>* cachedOriginalTitles = nullptr
    ) const;

    // Побудувати ієрархічне дерево дочірніх вікон (аналог Spy++)
    std::vector<ChildWindowInfo> BuildChildWindowTree(HWND rootHwnd) const;

    // Отримати базові відомості про процес за його PID
    bool QueryProcessDetails(
        DWORD pid,
        std::wstring& outExeName,
        std::wstring& outFullPath,
        ProcessArch& outArch,
        DWORD& outPriorityClass,
        bool& outAccessDenied
    ) const;

    // Швидко отримати лише ім'я файлу процесу (наприклад, notepad.exe)
    std::wstring GetProcessExeName(DWORD pid) const;

    // Читання тексту вікна та імені його класу
    static std::wstring ReadWindowTitle(HWND hwnd);
    static std::wstring ReadChildControlText(HWND hwnd);
    static std::wstring ReadWindowClassName(HWND hwnd);

    // Керування обраним вікном і процесом
    static bool SetWindowTopMost(HWND hwnd, bool enable);
    static bool MinimizeWindow(HWND hwnd);
    static bool MaximizeWindow(HWND hwnd);
    static bool RestoreWindow(HWND hwnd);
    static bool FocusWindow(HWND hwnd);
    static bool CloseWindowGracefully(HWND hwnd);
    static bool TerminateWindowProcess(DWORD pid, DWORD* outErrorCode = nullptr);

    // Підсвічування обраного вікна червоною рамкою на робочому столі
    static bool DrawHighlightFrame(HWND hwnd, RECT* outDrawnRect = nullptr, int borderThickness = 4);
    static void ClearHighlightFrame(const RECT& rect, HWND hwnd = nullptr);

    // Розшифровка бітових масок GWL_STYLE і GWL_EXSTYLE у читабельний список прапорів
    static std::string DecodeWindowStyles(LONG_PTR style);
    static std::string DecodeWindowExStyles(LONG_PTR exStyle);

private:
    struct CachedProcessInfo {
        std::wstring exeName;
        std::wstring fullPath;
        ProcessArch arch = ProcessArch::Unknown;
        DWORD priorityClass = 0;
        bool accessDenied = false;
    };

    static ProcessArch DetectProcessArchitecture(HANDLE hProcess);
    static std::wstring ExtractFileName(const std::wstring& fullPath);
    void FillWindowRecord(
        HWND hwnd,
        WindowInfo& outInfo,
        std::unordered_map<DWORD, CachedProcessInfo>& procCache,
        const std::unordered_map<HWND, std::wstring>* cachedOriginalTitles
    ) const;
};