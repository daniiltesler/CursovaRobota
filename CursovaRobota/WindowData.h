#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <string>
#include <vector>
#include <cstdint>
#include <cstdio>
#include <cstring>

// Архітектура процесу, якому належить вікно
enum class ProcessArch {
    Unknown = 0,
    X86,
    X64,
    Arm64
};

// Переклад архітектури у текст для таблиці та CSV
inline const char* ArchToString(ProcessArch arch) {
    switch (arch) {
    case ProcessArch::X86:   return "x86";
    case ProcessArch::X64:   return "x64";
    case ProcessArch::Arm64: return "ARM64";
    default:                 return "Невідомо";
    }
}

// Зрозуміла назва класу пріоритету процесу для інтерфейсу
inline const char* PriorityToString(DWORD priorityClass) {
    switch (priorityClass) {
    case IDLE_PRIORITY_CLASS:         return "Низький";
    case BELOW_NORMAL_PRIORITY_CLASS: return "Нижче звичайного";
    case NORMAL_PRIORITY_CLASS:       return "Звичайний";
    case ABOVE_NORMAL_PRIORITY_CLASS: return "Вище звичайного";
    case HIGH_PRIORITY_CLASS:         return "Високий";
    case REALTIME_PRIORITY_CLASS:     return "Реального часу";
    default:                          return "Невідомо";
    }
}

// Невеликі утиліти для конвертації рядків між WinAPI (UTF-16) і ImGui (UTF-8)
namespace StrUtil {

    inline std::string WideToUtf8(const std::wstring& wstr) {
        if (wstr.empty()) {
            return {};
        }

        int sizeNeeded = WideCharToMultiByte(
            CP_UTF8,
            0,
            wstr.data(),
            static_cast<int>(wstr.size()),
            nullptr,
            0,
            nullptr,
            nullptr
        );

        if (sizeNeeded <= 0) {
            return {};
        }

        std::string result(static_cast<size_t>(sizeNeeded), '\0');
        WideCharToMultiByte(
            CP_UTF8,
            0,
            wstr.data(),
            static_cast<int>(wstr.size()),
            result.data(),
            sizeNeeded,
            nullptr,
            nullptr
        );

        return result;
    }

    inline std::wstring Utf8ToWide(const std::string& str) {
        if (str.empty()) {
            return {};
        }

        int sizeNeeded = MultiByteToWideChar(
            CP_UTF8,
            0,
            str.data(),
            static_cast<int>(str.size()),
            nullptr,
            0
        );

        if (sizeNeeded <= 0) {
            return {};
        }

        std::wstring result(static_cast<size_t>(sizeNeeded), L'\0');
        MultiByteToWideChar(
            CP_UTF8,
            0,
            str.data(),
            static_cast<int>(str.size()),
            result.data(),
            sizeNeeded
        );

        return result;
    }

    // Форматування HWND у вигляд 0x001A0B2C або десяткового числа
    inline std::string FormatHwndUtf8(HWND hwnd, bool asHex = true) {
        char buf[32] = {};
        auto value = static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(hwnd));
        if (asHex) {
            std::snprintf(buf, sizeof(buf), "0x%08llX", value);
        }
        else {
            std::snprintf(buf, sizeof(buf), "%llu", value);
        }
        return std::string(buf);
    }

    inline std::wstring FormatHwndWide(HWND hwnd, bool asHex = true) {
        wchar_t buf[32] = {};
        auto value = static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(hwnd));
        if (asHex) {
            std::swprintf(buf, sizeof(buf) / sizeof(wchar_t), L"0x%08llX", value);
        }
        else {
            std::swprintf(buf, sizeof(buf) / sizeof(wchar_t), L"%llu", value);
        }
        return std::wstring(buf);
    }

} // namespace StrUtil

// Інформація про дочірнє вікно / елемент керування (для дерева на кшталт Spy++)
struct ChildWindowInfo {
    HWND hwnd = nullptr;
    HWND parentHwnd = nullptr;
    DWORD pid = 0;
    DWORD tid = 0;
    int controlId = 0;

    LONG_PTR style = 0;
    LONG_PTR exStyle = 0;
    bool isVisible = false;

    std::wstring className;
    std::wstring text;

    // Кеш у UTF-8, щоб не переганяти рядки щокадру в ImGui
    std::string classNameUtf8;
    std::string textUtf8;

    std::vector<ChildWindowInfo> children;
};

// Повна картка вікна верхнього рівня
struct WindowInfo {
    HWND hwnd = nullptr;
    HWND parentHwnd = nullptr;
    DWORD pid = 0;
    DWORD tid = 0;

    std::wstring originalTitle;
    std::wstring currentTitle;
    std::wstring exeName;
    std::wstring fullPath;
    std::wstring className;

    // Поля в UTF-8 для швидкого рендерингу, пошуку та експорту
    std::string originalTitleUtf8;
    std::string currentTitleUtf8;
    std::string exeNameUtf8;
    std::string fullPathUtf8;
    std::string classNameUtf8;

    LONG_PTR style = 0;     // GWL_STYLE
    LONG_PTR exStyle = 0;   // GWL_EXSTYLE
    ProcessArch arch = ProcessArch::Unknown;
    DWORD priorityClass = 0;
    RECT rect{ 0, 0, 0, 0 };

    bool isVisible = false;
    bool isTopMost = false;
    bool isMinimized = false;
    bool isMaximized = false;
    bool isTitleModified = false;
    bool accessDenied = false;
};

// Налаштування конструктора приписки до заголовків Windows
struct TitleFormatSettings {
    bool showHwnd = true;
    bool showPid = true;
    bool showTid = true;
    bool showProcessName = true;

    bool hwndInHex = true;         // true: 0x000A03C4, false: десятковий формат
    bool putAtBeginning = false;   // false: "Заголовок [...]", true: "[...] Заголовок"
    bool onlyVisible = true;       // чіпати тільки видимі вікна
    bool skipEmptyTitles = true;   // пропускати службові вікна без тексту
    bool skipOwnWindow = true;     // не модифікувати заголовок власного інспектора

    // 0: [ ... ], 1: ( ... ), 2: { ... }
    int bracketStyle = 0;
    char separator[16] = " | ";

    bool HasAnyFieldEnabled() const {
        return showHwnd || showPid || showTid || showProcessName;
    }

    bool operator==(const TitleFormatSettings& other) const {
        return showHwnd == other.showHwnd &&
            showPid == other.showPid &&
            showTid == other.showTid &&
            showProcessName == other.showProcessName &&
            hwndInHex == other.hwndInHex &&
            putAtBeginning == other.putAtBeginning &&
            onlyVisible == other.onlyVisible &&
            skipEmptyTitles == other.skipEmptyTitles &&
            skipOwnWindow == other.skipOwnWindow &&
            bracketStyle == other.bracketStyle &&
            std::strcmp(separator, other.separator) == 0;
    }

    bool operator!=(const TitleFormatSettings& other) const {
        return !(*this == other);
    }
};