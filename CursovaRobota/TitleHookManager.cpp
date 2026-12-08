#include "TitleHookManager.h"
#include <vector>
#include <cstdio>

TitleHookManager* TitleHookManager::s_instance = nullptr;

namespace {

    // Простий RAII-запобіжник, щоб m_internalUpdate гарантовано скидався при виході з функції
    struct ScopedFlagGuard {
        bool& flag;
        bool prevValue;

        explicit ScopedFlagGuard(bool& target) : flag(target), prevValue(target) {
            flag = true;
        }
        ~ScopedFlagGuard() {
            flag = prevValue;
        }
    };

    // Повертає пару дужок відповідно до обраного стилю в конструкторі
    void GetBrackets(int styleIndex, wchar_t& openBr, wchar_t& closeBr) {
        switch (styleIndex) {
        case 1:
            openBr = L'(';
            closeBr = L')';
            break;
        case 2:
            openBr = L'{';
            closeBr = L'}';
            break;
        default:
            openBr = L'[';
            closeBr = L']';
            break;
        }
    }

    // Прибрати пробіли з початку і кінця wide-рядка
    std::wstring TrimSpaces(const std::wstring& s) {
        size_t start = 0;
        while (start < s.size() && (s[start] == L' ' || s[start] == L'\t')) {
            ++start;
        }
        size_t end = s.size();
        while (end > start && (s[end - 1] == L' ' || s[end - 1] == L'\t')) {
            --end;
        }
        return s.substr(start, end - start);
    }

    // Контекст для збору всіх відкритих вікон верхнього рівня при запуску хука
    struct AllWindowsCollector {
        std::vector<HWND> hwnds;
    };

    BOOL CALLBACK CollectAllTopLevelProc(HWND hwnd, LPARAM lParam) {
        auto* collector = reinterpret_cast<AllWindowsCollector*>(lParam);
        if (collector != nullptr && IsWindow(hwnd)) {
            collector->hwnds.push_back(hwnd);
        }
        return TRUE;
    }

    std::string CurrentTimePrefix() {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        char buf[16] = {};
        std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
        return std::string(buf);
    }

} // namespace

TitleHookManager::TitleHookManager(const ProcessInspector& inspector)
    : m_inspector(inspector) {
    s_instance = this;
}

TitleHookManager::~TitleHookManager() {
    // Гарантовано знімаємо хуки і повертаємо всім вікнам оригінальні заголовки при виході
    Stop(true);
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

bool TitleHookManager::Start(const TitleFormatSettings& settings) {
    m_settings = settings;

    if (m_active) {
        ApplyToAllOpenWindows();
        return true;
    }

    // Ставимо три точкові out-of-context хуки тільки на потрібні нам події
    m_hookCreate = SetWinEventHook(
        EVENT_OBJECT_CREATE,
        EVENT_OBJECT_CREATE,
        nullptr,
        WinEventProc,
        0,
        0,
        WINEVENT_OUTOFCONTEXT
    );

    m_hookDestroy = SetWinEventHook(
        EVENT_OBJECT_DESTROY,
        EVENT_OBJECT_DESTROY,
        nullptr,
        WinEventProc,
        0,
        0,
        WINEVENT_OUTOFCONTEXT
    );

    m_hookNameChange = SetWinEventHook(
        EVENT_OBJECT_NAMECHANGE,
        EVENT_OBJECT_NAMECHANGE,
        nullptr,
        WinEventProc,
        0,
        0,
        WINEVENT_OUTOFCONTEXT
    );

    if (m_hookCreate == nullptr || m_hookDestroy == nullptr || m_hookNameChange == nullptr) {
        Stop(false);
        return false;
    }

    m_active = true;
    m_dataChanged = true;
    PushLogEntry("START", m_ownHwnd, L"Моніторинг і підміна заголовків запущені");

    ApplyToAllOpenWindows();
    return true;
}

void TitleHookManager::Stop(bool restoreTitles) {
    if (m_hookCreate != nullptr) {
        UnhookWinEvent(m_hookCreate);
        m_hookCreate = nullptr;
    }
    if (m_hookDestroy != nullptr) {
        UnhookWinEvent(m_hookDestroy);
        m_hookDestroy = nullptr;
    }
    if (m_hookNameChange != nullptr) {
        UnhookWinEvent(m_hookNameChange);
        m_hookNameChange = nullptr;
    }

    bool wasActive = m_active;
    m_active = false;

    if (restoreTitles) {
        RestoreAllTitles();
    }

    if (wasActive) {
        PushLogEntry("STOP", m_ownHwnd, L"Хуки знято, заголовки відновлено");
        m_dataChanged = true;
    }
}

void TitleHookManager::UpdateSettings(const TitleFormatSettings& newSettings) {
    if (m_settings == newSettings) {
        return;
    }

    m_settings = newSettings;

    if (!m_active) {
        return;
    }

    // Якщо користувач вимкнув усі поля в конструкторі — просто повертаємо чисті заголовки
    if (!m_settings.HasAnyFieldEnabled()) {
        RestoreAllTitles();
        return;
    }

    // Перевіряємо вже змінені вікна: якщо якесь більше не підпадає під фільтр (наприклад skipOwnWindow),
    // повертаємо йому початковий заголовок
    std::vector<HWND> toRestore;
    for (const auto& kv : m_originalTitles) {
        if (!IsWindow(kv.first) || !IsEligibleTopLevelWindow(kv.first)) {
            toRestore.push_back(kv.first);
        }
    }
    for (HWND hwnd : toRestore) {
        RestoreSingleWindow(hwnd);
    }

    // Перемальовуємо заголовки всіх актуальних вікон за новим шаблоном
    ApplyToAllOpenWindows();
    m_dataChanged = true;
}

size_t TitleHookManager::RestoreAllTitles() {
    ScopedFlagGuard guard(m_internalUpdate);
    size_t restoredCount = 0;

    for (const auto& entry : m_originalTitles) {
        HWND hwnd = entry.first;
        const std::wstring& originalTitle = entry.second;

        if (!IsWindow(hwnd) || IsHungAppWindow(hwnd)) {
            continue;
        }

        std::wstring currentTitle = ProcessInspector::ReadWindowTitle(hwnd);
        if (currentTitle != originalTitle) {
            if (SetWindowTextW(hwnd, originalTitle.c_str()) != FALSE) {
                ++restoredCount;
            }
        }
    }

    m_originalTitles.clear();
    m_lastAppliedTitles.clear();
    m_lastAppliedTags.clear();
    m_lastWriteTick.clear();
    m_dataChanged = true;

    return restoredCount;
}

bool TitleHookManager::ApplyToSingleWindow(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }
    bool ok = ApplyInternal(hwnd, true);
    if (ok) {
        m_dataChanged = true;
    }
    return ok;
}

bool TitleHookManager::RestoreSingleWindow(HWND hwnd) {
    auto it = m_originalTitles.find(hwnd);
    if (it == m_originalTitles.end()) {
        return false;
    }

    std::wstring originalTitle = it->second;
    bool ok = false;

    if (IsWindow(hwnd) && !IsHungAppWindow(hwnd)) {
        ScopedFlagGuard guard(m_internalUpdate);
        ok = (SetWindowTextW(hwnd, originalTitle.c_str()) != FALSE);
    }

    m_originalTitles.erase(it);
    m_lastAppliedTitles.erase(hwnd);
    m_lastAppliedTags.erase(hwnd);
    m_lastWriteTick.erase(hwnd);
    m_dataChanged = true;

    return ok;
}

bool TitleHookManager::ConsumeDataChangedFlag() {
    bool changed = m_dataChanged;
    m_dataChanged = false;
    return changed;
}

void CALLBACK TitleHookManager::WinEventProc(
    HWINEVENTHOOK /*hWinEventHook*/,
    DWORD event,
    HWND hwnd,
    LONG idObject,
    LONG idChild,
    DWORD /*idEventThread*/,
    DWORD /*dwmsEventTime*/
) {
    if (s_instance != nullptr) {
        s_instance->HandleWinEvent(event, hwnd, idObject, idChild);
    }
}

void TitleHookManager::HandleWinEvent(DWORD event, HWND hwnd, LONG idObject, LONG idChild) {
    if (!m_active || m_internalUpdate) {
        return;
    }

    // Нас цікавлять тільки самі вікна, а не внутрішні кнопки, курсори чи елементи меню
    if (hwnd == nullptr || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) {
        return;
    }

    if (event == EVENT_OBJECT_DESTROY) {
        bool wasTracked = (m_originalTitles.erase(hwnd) > 0);
        m_lastAppliedTitles.erase(hwnd);
        m_lastAppliedTags.erase(hwnd);
        m_lastWriteTick.erase(hwnd);

        if (wasTracked) {
            ++m_eventsHandled;
            m_dataChanged = true;
            PushLogEntry("DESTROY", hwnd, L"Вікно закрито, запис видалено з кешу");
        }
        return;
    }

    if (!IsEligibleTopLevelWindow(hwnd)) {
        return;
    }

    if (event == EVENT_OBJECT_CREATE) {
        ++m_eventsHandled;
        m_dataChanged = true;
        if (ApplyInternal(hwnd, true)) {
            auto origIt = m_originalTitles.find(hwnd);
            PushLogEntry("CREATE", hwnd, origIt != m_originalTitles.end() ? origIt->second : L"");
        }
        return;
    }

    if (event == EVENT_OBJECT_NAMECHANGE) {
        std::wstring currentTitle = ProcessInspector::ReadWindowTitle(hwnd);

        // Перевірка №1: це асинхронна "луна" після нашого власного SetWindowTextW — ігноруємо
        auto appliedIt = m_lastAppliedTitles.find(hwnd);
        if (appliedIt != m_lastAppliedTitles.end() && appliedIt->second == currentTitle) {
            return;
        }

        // Перевірка №2: якщо вікно занадто часто саме повертає оригінальний заголовок (< 180 мс),
        // не зациклюємося у боротьбі з ним
        auto tickIt = m_lastWriteTick.find(hwnd);
        auto origIt = m_originalTitles.find(hwnd);
        if (tickIt != m_lastWriteTick.end() && origIt != m_originalTitles.end()) {
            ULONGLONG elapsed = GetTickCount64() - tickIt->second;
            if (elapsed < 180 && currentTitle == origIt->second) {
                return;
            }
        }

        // Програма сама змінила свій заголовок (наприклад, перемкнулася вкладка в браузері).
        // Очищаємо можливий залишок нашої старої приписки та оновлюємо оригінал у кеші.
        std::wstring cleanTitle = StripExistingTag(hwnd, currentTitle);
        if (m_settings.skipEmptyTitles && cleanTitle.empty()) {
            return;
        }

        m_originalTitles[hwnd] = cleanTitle;
        ++m_eventsHandled;
        m_dataChanged = true;

        if (ApplyInternal(hwnd, true)) {
            PushLogEntry("RENAME", hwnd, cleanTitle);
        }
    }
}

bool TitleHookManager::IsEligibleTopLevelWindow(HWND hwnd) const {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }

    // Відсіюємо дочірні елементи керування (кнопки, поля вводу тощо)
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_CHILD) != 0) {
        return false;
    }
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) {
        return false;
    }

    if (m_settings.skipOwnWindow && m_ownHwnd != nullptr && hwnd == m_ownHwnd) {
        return false;
    }

    if (m_settings.onlyVisible && !IsWindowVisible(hwnd)) {
        return false;
    }

    // Не чіпаємо системний робочий стіл і панель завдань
    std::wstring cls = ProcessInspector::ReadWindowClassName(hwnd);
    if (cls == L"Progman" || cls == L"WorkerW" || cls == L"Shell_TrayWnd" || cls == L"Shell_SecondaryTrayWnd") {
        return false;
    }

    return true;
}

bool TitleHookManager::ApplyInternal(HWND hwnd, bool allowCachedOriginal) {
    if (!m_settings.HasAnyFieldEnabled()) {
        return false;
    }

    if (!IsEligibleTopLevelWindow(hwnd) || IsHungAppWindow(hwnd)) {
        return false;
    }

    std::wstring originalTitle;
    auto origIt = m_originalTitles.find(hwnd);

    if (allowCachedOriginal && origIt != m_originalTitles.end()) {
        originalTitle = origIt->second;
    }
    else {
        std::wstring current = ProcessInspector::ReadWindowTitle(hwnd);
        originalTitle = StripExistingTag(hwnd, current);
    }

    if (m_settings.skipEmptyTitles && originalTitle.empty()) {
        return false;
    }

    DWORD pid = 0;
    DWORD tid = GetWindowThreadProcessId(hwnd, &pid);

    std::wstring tag = BuildTagWide(hwnd, pid, tid, m_settings);
    if (tag.empty()) {
        return false;
    }

    std::wstring decorated = CombineTitleWithTag(originalTitle, tag, m_settings);
    std::wstring actualNow = ProcessInspector::ReadWindowTitle(hwnd);
    if (actualNow == decorated) {
        // Уже має потрібний вигляд — зайвий раз WinAPI не смикаємо
        m_originalTitles[hwnd] = originalTitle;
        m_lastAppliedTitles[hwnd] = decorated;
        m_lastAppliedTags[hwnd] = tag;
        return true;
    }

    bool hadOriginalBefore = (origIt != m_originalTitles.end());
    if (!hadOriginalBefore) {
        m_originalTitles[hwnd] = originalTitle;
    }
    m_lastAppliedTitles[hwnd] = decorated;
    m_lastAppliedTags[hwnd] = tag;
    m_lastWriteTick[hwnd] = GetTickCount64();

    BOOL applied = FALSE;
    {
        ScopedFlagGuard guard(m_internalUpdate);
        applied = SetWindowTextW(hwnd, decorated.c_str());
    }

    if (!applied) {
        // Якщо доступу не вистачило (наприклад, вікно від адміністратора), не засмічуємо кеш
        if (!hadOriginalBefore) {
            m_originalTitles.erase(hwnd);
            m_lastAppliedTitles.erase(hwnd);
            m_lastAppliedTags.erase(hwnd);
        }
        return false;
    }

    return true;
}

void TitleHookManager::ApplyToAllOpenWindows() {
    AllWindowsCollector collector;
    EnumWindows(CollectAllTopLevelProc, reinterpret_cast<LPARAM>(&collector));

    for (HWND hwnd : collector.hwnds) {
        ApplyInternal(hwnd, true);
    }
}

std::wstring TitleHookManager::BuildTagWide(
    HWND hwnd,
    DWORD pid,
    DWORD tid,
    const TitleFormatSettings& settings
) const {
    if (!settings.HasAnyFieldEnabled()) {
        return {};
    }

    std::wstring sep = StrUtil::Utf8ToWide(settings.separator);
    if (sep.empty()) {
        sep = L" | ";
    }

    std::wstring body;
    auto appendPart = [&](const std::wstring& part) {
        if (part.empty()) {
            return;
        }
        if (!body.empty()) {
            body += sep;
        }
        body += part;
        };

    if (settings.showHwnd) {
        appendPart(L"HWND: " + StrUtil::FormatHwndWide(hwnd, settings.hwndInHex));
    }
    if (settings.showPid) {
        appendPart(L"PID: " + std::to_wstring(pid));
    }
    if (settings.showTid) {
        appendPart(L"TID: " + std::to_wstring(tid));
    }
    if (settings.showProcessName) {
        appendPart(m_inspector.GetProcessExeName(pid));
    }

    if (body.empty()) {
        return {};
    }

    wchar_t openBr = L'[';
    wchar_t closeBr = L']';
    GetBrackets(settings.bracketStyle, openBr, closeBr);

    std::wstring result;
    result.reserve(body.size() + 2);
    result.push_back(openBr);
    result += body;
    result.push_back(closeBr);
    return result;
}

std::wstring TitleHookManager::CombineTitleWithTag(
    const std::wstring& originalTitle,
    const std::wstring& tag,
    const TitleFormatSettings& settings
) const {
    if (originalTitle.empty()) {
        return tag;
    }

    if (settings.putAtBeginning) {
        return tag + L" " + originalTitle;
    }
    return originalTitle + L" " + tag;
}

std::wstring TitleHookManager::StripExistingTag(HWND hwnd, const std::wstring& title) const {
    auto tagIt = m_lastAppliedTags.find(hwnd);
    if (tagIt == m_lastAppliedTags.end() || tagIt->second.empty()) {
        return title;
    }

    const std::wstring& tag = tagIt->second;
    size_t pos = title.find(tag);
    if (pos == std::wstring::npos) {
        return title;
    }

    std::wstring cleaned = title;
    cleaned.erase(pos, tag.size());
    return TrimSpaces(cleaned);
}

std::string TitleHookManager::BuildPreviewUtf8(const TitleFormatSettings& settings) {
    if (!settings.HasAnyFieldEnabled()) {
        return "Без назви - Блокнот";
    }

    std::string sep = settings.separator;
    if (sep.empty()) {
        sep = " | ";
    }

    std::string body;
    auto addPart = [&](const std::string& p) {
        if (!body.empty()) {
            body += sep;
        }
        body += p;
        };

    if (settings.showHwnd) {
        addPart(settings.hwndInHex ? "HWND: 0x001A0B2C" : "HWND: 1706796");
    }
    if (settings.showPid) {
        addPart("PID: 4812");
    }
    if (settings.showTid) {
        addPart("TID: 9044");
    }
    if (settings.showProcessName) {
        addPart("notepad.exe");
    }

    char openBr = '[';
    char closeBr = ']';
    if (settings.bracketStyle == 1) {
        openBr = '(';
        closeBr = ')';
    }
    else if (settings.bracketStyle == 2) {
        openBr = '{';
        closeBr = '}';
    }

    std::string tag = std::string(1, openBr) + body + std::string(1, closeBr);
    if (settings.putAtBeginning) {
        return tag + " Без назви - Блокнот";
    }
    return "Без назви - Блокнот " + tag;
}

void TitleHookManager::PushLogEntry(const char* eventTag, HWND hwnd, const std::wstring& details) {
    std::string line = "[" + CurrentTimePrefix() + "] " + eventTag;
    if (hwnd != nullptr) {
        line += " (" + StrUtil::FormatHwndUtf8(hwnd, true) + ")";
    }
    if (!details.empty()) {
        line += " — " + StrUtil::WideToUtf8(details);
    }

    m_eventLog.push_front(std::move(line));
    if (m_eventLog.size() > kMaxLogEntries) {
        m_eventLog.pop_back();
    }
}