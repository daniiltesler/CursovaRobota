#pragma once

#include "WindowData.h"
#include "ProcessInspector.h"
#include <unordered_map>
#include <unordered_set>
#include <deque>
#include <string>
#include <cstdint>

// Менеджер перехоплення подій вікон через SetWinEventHook і зміни їхніх заголовків
class TitleHookManager {
public:
    explicit TitleHookManager(const ProcessInspector& inspector);
    ~TitleHookManager();

    TitleHookManager(const TitleHookManager&) = delete;
    TitleHookManager& operator=(const TitleHookManager&) = delete;

    void SetOwnWindow(HWND ownHwnd) { m_ownHwnd = ownHwnd; }

    bool Start(const TitleFormatSettings& settings);
    void Stop(bool restoreTitles = true);
    void UpdateSettings(const TitleFormatSettings& newSettings);
    size_t RestoreAllTitles();

    bool ApplyToSingleWindow(HWND hwnd);
    bool RestoreSingleWindow(HWND hwnd, bool addToIgnored = true);

    static std::string BuildPreviewUtf8(const TitleFormatSettings& settings);

    bool IsActive() const { return m_active; }
    const TitleFormatSettings& GetSettings() const { return m_settings; }
    const std::unordered_map<HWND, std::wstring>& GetOriginalTitlesMap() const { return m_originalTitles; }

    size_t GetModifiedCount() const { return m_originalTitles.size(); }
    uint64_t GetEventsHandledCount() const { return m_eventsHandled; }
    const std::deque<std::string>& GetEventLog() const { return m_eventLog; }
    void ClearEventLog() { m_eventLog.clear(); }

    bool ConsumeDataChangedFlag();

private:
    static void CALLBACK WinEventProc(
        HWINEVENTHOOK hWinEventHook,
        DWORD event,
        HWND hwnd,
        LONG idObject,
        LONG idChild,
        DWORD idEventThread,
        DWORD dwmsEventTime
    );

    void HandleWinEvent(DWORD event, HWND hwnd, LONG idObject, LONG idChild);

    bool IsEligibleTopLevelWindow(HWND hwnd) const;
    bool ApplyInternal(HWND hwnd, bool allowCachedOriginal);
    void ApplyToAllOpenWindows();

    std::wstring BuildTagWide(HWND hwnd, DWORD pid, DWORD tid, const TitleFormatSettings& settings) const;
    std::wstring CombineTitleWithTag(const std::wstring& originalTitle, const std::wstring& tag, const TitleFormatSettings& settings) const;
    std::wstring StripExistingTag(HWND hwnd, const std::wstring& title) const;

    void PushLogEntry(const char* eventTag, HWND hwnd, const std::wstring& details);

    static TitleHookManager* s_instance;

    const ProcessInspector& m_inspector;
    HWND m_ownHwnd = nullptr;

    HWINEVENTHOOK m_hookCreate = nullptr;
    HWINEVENTHOOK m_hookDestroy = nullptr;
    HWINEVENTHOOK m_hookNameChange = nullptr;

    bool m_active = false;
    bool m_internalUpdate = false;
    bool m_dataChanged = false;
    uint64_t m_eventsHandled = 0;

    TitleFormatSettings m_settings{};

    std::unordered_map<HWND, std::wstring> m_originalTitles;
    std::unordered_map<HWND, std::wstring> m_lastAppliedTitles;
    std::unordered_map<HWND, std::wstring> m_lastAppliedTags;
    std::unordered_map<HWND, ULONGLONG> m_lastWriteTick;
    std::unordered_set<HWND> m_ignoredWindows;

    std::deque<std::string> m_eventLog;
    static constexpr size_t kMaxLogEntries = 80;
};