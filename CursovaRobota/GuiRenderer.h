#pragma once

#include "WindowData.h"
#include "PrivilegeManager.h"
#include "ProcessInspector.h"
#include "TitleHookManager.h"

#include <vector>
#include <string>

// Основний клас графічного інтерфейсу на Dear ImGui
class GuiRenderer {
public:
    GuiRenderer(
        PrivilegeManager& privilegeManager,
        ProcessInspector& inspector,
        TitleHookManager& hookManager
    );
    ~GuiRenderer();

    // Налаштування темної теми ImGui один раз після створення контексту
    void ApplyTheme() const;

    // Викликається щокадру з головного циклу рендерингу
    void RenderFrame();

    // Зняти червону рамку підсвічування, якщо вона ще активна при закритті програми
    void ClearActiveHighlight();

private:
    void RefreshWindowList();
    void RefreshChildTree(HWND targetHwnd);
    void ApplySorting();

    void RenderTopControlBar();
    void RenderFormatBuilder();
    void RenderFilterBar();
    void RenderWindowTable(float tableHeight);
    void RenderRowContextMenu(const WindowInfo& info);
    void RenderBottomInspector();
    void RenderDetailsTab(const WindowInfo* selected);
    void RenderChildTreeTab(const WindowInfo* selected);
    void RenderChildNodeRecursive(const ChildWindowInfo& node);
    void RenderEventLogTab();
    void RenderTerminateModal();
    void RenderStatusBar();

    void StartHighlight(HWND hwnd, DWORD durationMs = 2000);
    void UpdateHighlight();

    bool ExportCurrentListToCsv();
    static std::string EscapeCsvField(const std::string& field);
    static bool ContainsCaseInsensitive(const std::string& text, const std::string& query);
    const WindowInfo* FindWindowByHwnd(HWND hwnd) const;
    void SetStatusMessage(const std::string& msg, bool isError = false);

    PrivilegeManager& m_privilegeManager;
    ProcessInspector& m_inspector;
    TitleHookManager& m_hookManager;

    TitleFormatSettings m_settings{};
    std::vector<WindowInfo> m_windows;
    std::vector<size_t> m_filteredIndices;

    // Параметри пошуку та автооновлення таблиці
    char m_searchBuffer[256] = {};
    bool m_includeHiddenWindows = false;
    bool m_hideEmptyTitles = true;
    bool m_autoRefresh = true;
    bool m_needRefresh = false;
    float m_refreshIntervalSec = 1.5f;
    ULONGLONG m_lastRefreshTick = 0;

    // Параметри сортування таблиці
    int m_sortColumnId = 2; // за замовчуванням сортуємо за ім'ям процесу
    bool m_sortAscending = true;

    // Обране вікно та його дерево дочірніх елементів
    HWND m_selectedHwnd = nullptr;
    HWND m_childTreeOwnerHwnd = nullptr;
    std::vector<ChildWindowInfo> m_childTree;
    HWND m_selectedChildHwnd = nullptr;
    ChildWindowInfo m_selectedChildCopy{};
    bool m_hasSelectedChild = false;

    // Стан підсвічування вікна червоною рамкою
    bool m_highlightActive = false;
    HWND m_highlightHwnd = nullptr;
    RECT m_lastHighlightRect{ 0, 0, 0, 0 };
    ULONGLONG m_highlightEndTick = 0;
    ULONGLONG m_lastHighlightDrawTick = 0;

    // Модальне вікно підтвердження завершення процесу
    bool m_openTerminateModal = false;
    DWORD m_pendingTerminatePid = 0;
    std::string m_pendingTerminateName;

    // Нижній рядок повідомлень про останню дію
    std::string m_statusMessage;
    bool m_statusIsError = false;
};