#pragma once

#include "WindowData.h"
#include "ProcessInspector.h"
#include <unordered_map>
#include <deque>
#include <string>
#include <cstdint>

// Менеджер перехоплення подій вікон через SetWinEventHook і безпечної зміни їхніх заголовків
class TitleHookManager {
public:
    explicit TitleHookManager(const ProcessInspector& inspector);
    ~TitleHookManager();

    // Забороняємо копіювання, бо клас володіє системними дескрипторами HWINEVENTHOOK
    TitleHookManager(const TitleHookManager&) = delete;
    TitleHookManager& operator=(const TitleHookManager&) = delete;

    // Вказати HWND нашого власного вікна інспектора (для опції skipOwnWindow)
    void SetOwnWindow(HWND ownHwnd) { m_ownHwnd = ownHwnd; }

    // Запуск перехоплення подій та початкова модифікація відкритих вікон
    bool Start(const TitleFormatSettings& settings);

    // Зупинка хуків із опційним (за замовчуванням обов'язковим) відновленням заголовків
    void Stop(bool restoreTitles = true);

    // Оновити формат приписки на льоту без перезапуску програми
    void UpdateSettings(const TitleFormatSettings& newSettings);

    // Повернути всім зміненим вікнам їхні оригінальні заголовки
    size_t RestoreAllTitles();

    // Ручна робота з одним конкретним вікном (для контекстного меню ПКМ)
    bool ApplyToSingleWindow(HWND hwnd);
    bool RestoreSingleWindow(HWND hwnd);

    // Побудова рядка-попереднього перегляду для конструктора формату в інтерфейсі
    static std::string BuildPreviewUtf8(const TitleFormatSettings& settings);

    bool IsActive() const { return m_active; }
    const TitleFormatSettings& GetSettings() const { return m_settings; }
    const std::unordered_map<HWND, std::wstring>& GetOriginalTitlesMap() const { return m_originalTitles; }

    size_t GetModifiedCount() const { return m_originalTitles.size(); }
    uint64_t GetEventsHandledCount() const { return m_eventsHandled; }
    const std::deque<std::string>& GetEventLog() const { return m_eventLog; }
    void ClearEventLog() { m_eventLog.clear(); }

    // Повертає true, якщо від останньої перевірки відбулися події створення/закриття/перейменування вікон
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

    // Кеш вихідних заголовків для гарантованого відновлення
    std::unordered_map<HWND, std::wstring> m_originalTitles;
    // Останній текст, який ми самі записали у вікно (захист від асинхронної рекурсії)
    std::unordered_map<HWND, std::wstring> m_lastAppliedTitles;
    // Остання додана приписка для конкретного вікна (щоб прибирати дублікати)
    std::unordered_map<HWND, std::wstring> m_lastAppliedTags;
    // Мітка часу останнього SetWindowTextW, щоб не сперечатися у циклі з агресивними вікнами
    std::unordered_map<HWND, ULONGLONG> m_lastWriteTick;

    // Невеликий журнал останніх перехоплених подій для відображення в UI
    std::deque<std::string> m_eventLog;
    static constexpr size_t kMaxLogEntries = 80;
};