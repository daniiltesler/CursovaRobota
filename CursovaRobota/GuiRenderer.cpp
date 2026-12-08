#include "GuiRenderer.h"
#include "imgui.h"

#include <commdlg.h>
#include <fstream>
#include <algorithm>
#include <cctype>
#include <cstdio>

#pragma comment(lib, "comdlg32.lib")

namespace {

    // Ідентифікатори колонок головної таблиці для сортування
    enum TableColumnId {
        Col_Hwnd = 0,
        Col_Title = 1,
        Col_Process = 2,
        Col_Pid = 3,
        Col_Tid = 4,
        Col_Arch = 5,
        Col_Class = 6,
        Col_Status = 7
    };

    // Простий порівнювач рядків без урахування регістру (для ASCII та базового тексту)
    std::string ToLowerAscii(const std::string& input) {
        std::string out = input;
        for (char& ch : out) {
            if (ch >= 'A' && ch <= 'Z') {
                ch = static_cast<char>(ch - 'A' + 'a');
            }
        }
        return out;
    }

    // Прибрати переноси рядків, щоб таблиця і дерево виглядали акуратно
    std::string SanitizeSingleLine(const std::string& text, size_t maxLen = 120) {
        std::string res;
        res.reserve(text.size());
        for (char c : text) {
            if (c == '\r' || c == '\n' || c == '\t') {
                res.push_back(' ');
            }
            else {
                res.push_back(c);
            }
            if (res.size() >= maxLen) {
                res += "...";
                break;
            }
        }
        return res;
    }

    // Діалог вибору файлу для збереження CSV через стандартний WinAPI
    bool ShowSaveCsvDialog(HWND owner, std::wstring& outFilePath) {
        wchar_t fileBuf[MAX_PATH] = L"windows_inspector_export.csv";

        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = owner;
        ofn.lpstrFilter = L"CSV файли (*.csv)\0*.csv\0Усі файли (*.*)\0*.*\0";
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrDefExt = L"csv";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

        if (GetSaveFileNameW(&ofn) != FALSE) {
            outFilePath = fileBuf;
            return true;
        }
        return false;
    }

} // namespace

GuiRenderer::GuiRenderer(
    PrivilegeManager& privilegeManager,
    ProcessInspector& inspector,
    TitleHookManager& hookManager
)
    : m_privilegeManager(privilegeManager),
    m_inspector(inspector),
    m_hookManager(hookManager) {
    RefreshWindowList();
    SetStatusMessage("Готово до роботи. Натисніть «Старт», щоб додати системні дані у заголовки вікон.");
}

GuiRenderer::~GuiRenderer() {
    ClearActiveHighlight();
}

void GuiRenderer::ApplyTheme() const {
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();

    style.WindowRounding = 0.0f;
    style.FrameRounding = 4.0f;
    style.GrabRounding = 4.0f;
    style.PopupRounding = 4.0f;
    style.TabRounding = 4.0f;
    style.ScrollbarRounding = 6.0f;

    style.WindowPadding = ImVec2(10.0f, 8.0f);
    style.FramePadding = ImVec2(8.0f, 5.0f);
    style.ItemSpacing = ImVec2(8.0f, 6.0f);
    style.CellPadding = ImVec2(6.0f, 4.0f);

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_WindowBg] = ImVec4(0.10f, 0.11f, 0.13f, 1.00f);
    colors[ImGuiCol_ChildBg] = ImVec4(0.12f, 0.13f, 0.16f, 1.00f);
    colors[ImGuiCol_FrameBg] = ImVec4(0.18f, 0.20f, 0.24f, 1.00f);
    colors[ImGuiCol_FrameBgHovered] = ImVec4(0.24f, 0.27f, 0.33f, 1.00f);
    colors[ImGuiCol_Header] = ImVec4(0.20f, 0.36f, 0.56f, 0.70f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(0.25f, 0.45f, 0.70f, 0.85f);
    colors[ImGuiCol_HeaderActive] = ImVec4(0.28f, 0.50f, 0.78f, 1.00f);
    colors[ImGuiCol_Button] = ImVec4(0.22f, 0.26f, 0.33f, 1.00f);
    colors[ImGuiCol_ButtonHovered] = ImVec4(0.29f, 0.35f, 0.45f, 1.00f);
    colors[ImGuiCol_ButtonActive] = ImVec4(0.18f, 0.22f, 0.28f, 1.00f);
    colors[ImGuiCol_TableHeaderBg] = ImVec4(0.16f, 0.18f, 0.22f, 1.00f);
    colors[ImGuiCol_TableRowBgAlt] = ImVec4(1.00f, 1.00f, 1.00f, 0.03f);
    colors[ImGuiCol_Tab] = ImVec4(0.16f, 0.18f, 0.22f, 1.00f);
    colors[ImGuiCol_TabHovered] = ImVec4(0.26f, 0.46f, 0.72f, 0.85f);
    colors[ImGuiCol_TabSelected] = ImVec4(0.22f, 0.40f, 0.64f, 1.00f);
}

void GuiRenderer::RenderFrame() {
    UpdateHighlight();

    // Періодичне оновлення списку вікон або миттєве після подій від хука
    ULONGLONG now = GetTickCount64();
    bool hookSignaledChange = m_hookManager.ConsumeDataChangedFlag();
    ULONGLONG intervalMs = static_cast<ULONGLONG>(m_refreshIntervalSec * 1000.0f);

    if (hookSignaledChange || (m_autoRefresh && (now - m_lastRefreshTick >= intervalMs))) {
        RefreshWindowList();
    }

    // Розгортаємо головне вікно ImGui на весь клієнтський простір Win32-вікна
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);

    ImGuiWindowFlags rootFlags =
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavFocus;

    ImGui::Begin("##MainInspectorRoot", nullptr, rootFlags);

    RenderTopControlBar();
    ImGui::Separator();

    RenderFormatBuilder();
    ImGui::Separator();

    RenderFilterBar();

    // Розраховуємо висоту таблиці та нижньої панелі деталей динамічно під розмір вікна
    float remainingHeight = ImGui::GetContentRegionAvail().y;
    float statusBarHeight = 28.0f;
    float bottomPanelMinHeight = 215.0f;
    float usableHeight = remainingHeight - statusBarHeight - 8.0f;

    float tableHeight = usableHeight * 0.56f;
    if (usableHeight - tableHeight < bottomPanelMinHeight) {
        tableHeight = usableHeight - bottomPanelMinHeight;
    }
    if (tableHeight < 140.0f) {
        tableHeight = 140.0f;
    }

    RenderWindowTable(tableHeight);
    ImGui::Spacing();
    RenderBottomInspector();
    RenderStatusBar();

    RenderTerminateModal();

    ImGui::End();
}

void GuiRenderer::RefreshWindowList() {
    m_windows = m_inspector.EnumerateTopLevelWindows(
        m_includeHiddenWindows,
        &m_hookManager.GetOriginalTitlesMap()
    );
    m_lastRefreshTick = GetTickCount64();

    // Будуємо індекси вікон, що відповідають поточному пошуковому запиту
    m_filteredIndices.clear();
    m_filteredIndices.reserve(m_windows.size());

    std::string query(m_searchBuffer);
    for (size_t i = 0; i < m_windows.size(); ++i) {
        const WindowInfo& w = m_windows[i];
        if (!query.empty()) {
            std::string hwndHex = StrUtil::FormatHwndUtf8(w.hwnd, true);
            std::string pidStr = std::to_string(w.pid);
            std::string tidStr = std::to_string(w.tid);

            bool matched =
                ContainsCaseInsensitive(w.originalTitleUtf8, query) ||
                ContainsCaseInsensitive(w.currentTitleUtf8, query) ||
                ContainsCaseInsensitive(w.exeNameUtf8, query) ||
                ContainsCaseInsensitive(w.classNameUtf8, query) ||
                ContainsCaseInsensitive(hwndHex, query) ||
                ContainsCaseInsensitive(pidStr, query) ||
                ContainsCaseInsensitive(tidStr, query);

            if (!matched) {
                continue;
            }
        }
        m_filteredIndices.push_back(i);
    }

    ApplySorting();

    // Якщо обране вікно було закрите, скидаємо виділення
    if (m_selectedHwnd != nullptr && !IsWindow(m_selectedHwnd)) {
        m_selectedHwnd = nullptr;
        m_childTreeOwnerHwnd = nullptr;
        m_childTree.clear();
        m_hasSelectedChild = false;
    }
}

void GuiRenderer::RefreshChildTree(HWND targetHwnd) {
    m_childTreeOwnerHwnd = targetHwnd;
    m_selectedChildHwnd = nullptr;
    m_hasSelectedChild = false;

    if (targetHwnd == nullptr || !IsWindow(targetHwnd)) {
        m_childTree.clear();
        return;
    }

    m_childTree = m_inspector.BuildChildWindowTree(targetHwnd);
}

void GuiRenderer::ApplySorting() {
    auto cmp = [&](size_t idxA, size_t idxB) -> bool {
        const WindowInfo& a = m_windows[idxA];
        const WindowInfo& b = m_windows[idxB];

        int diff = 0;
        switch (m_sortColumnId) {
        case Col_Hwnd: {
            auto va = reinterpret_cast<uintptr_t>(a.hwnd);
            auto vb = reinterpret_cast<uintptr_t>(b.hwnd);
            diff = (va < vb) ? -1 : (va > vb ? 1 : 0);
            break;
        }
        case Col_Title: {
            std::string ta = ToLowerAscii(a.originalTitleUtf8);
            std::string tb = ToLowerAscii(b.originalTitleUtf8);
            diff = ta.compare(tb);
            break;
        }
        case Col_Process: {
            std::string pa = ToLowerAscii(a.exeNameUtf8);
            std::string pb = ToLowerAscii(b.exeNameUtf8);
            diff = pa.compare(pb);
            break;
        }
        case Col_Pid:
            diff = (a.pid < b.pid) ? -1 : (a.pid > b.pid ? 1 : 0);
            break;
        case Col_Tid:
            diff = (a.tid < b.tid) ? -1 : (a.tid > b.tid ? 1 : 0);
            break;
        case Col_Arch:
            diff = static_cast<int>(a.arch) - static_cast<int>(b.arch);
            break;
        case Col_Class: {
            std::string ca = ToLowerAscii(a.classNameUtf8);
            std::string cb = ToLowerAscii(b.classNameUtf8);
            diff = ca.compare(cb);
            break;
        }
        case Col_Status: {
            int sa = (a.isTitleModified ? 2 : 0) + (a.isTopMost ? 1 : 0);
            int sb = (b.isTitleModified ? 2 : 0) + (b.isTopMost ? 1 : 0);
            diff = sa - sb;
            break;
        }
        default:
            break;
        }

        if (diff == 0) {
            return reinterpret_cast<uintptr_t>(a.hwnd) < reinterpret_cast<uintptr_t>(b.hwnd);
        }
        return m_sortAscending ? (diff < 0) : (diff > 0);
        };

    std::sort(m_filteredIndices.begin(), m_filteredIndices.end(), cmp);
}

void GuiRenderer::RenderTopControlBar() {
    bool isRunning = m_hookManager.IsActive();

    // Кнопка Старт / Стоп із кольоровою індикацією
    if (!isRunning) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.50f, 0.24f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.20f, 0.62f, 0.30f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.13f, 0.40f, 0.19f, 1.00f));
        if (ImGui::Button("Старт перехоплення")) {
            if (!m_settings.HasAnyFieldEnabled()) {
                SetStatusMessage("Увімкніть хоча б одне поле у конструкторі формату перед запуском.", true);
            }
            else if (m_hookManager.Start(m_settings)) {
                RefreshWindowList();
                SetStatusMessage("Перехоплення подій запущено. Оновлено заголовків: " + std::to_string(m_hookManager.GetModifiedCount()));
            }
            else {
                SetStatusMessage("Не вдалося встановити системний хук SetWinEventHook.", true);
            }
        }
        ImGui::PopStyleColor(3);
    }
    else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.66f, 0.18f, 0.18f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.80f, 0.24f, 0.24f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.54f, 0.14f, 0.14f, 1.00f));
        if (ImGui::Button("Стоп і відновити")) {
            m_hookManager.Stop(true);
            RefreshWindowList();
            SetStatusMessage("Моніторинг зупинено, усі вихідні заголовки повернуто.");
        }
        ImGui::PopStyleColor(3);
    }

    ImGui::SameLine();
    if (ImGui::Button("Скинути заголовки")) {
        size_t restored = m_hookManager.RestoreAllTitles();
        RefreshWindowList();
        SetStatusMessage("Примусово відновлено заголовків: " + std::to_string(restored));
    }

    ImGui::SameLine();
    if (ImGui::Button("Оновити")) {
        RefreshWindowList();
        if (m_selectedHwnd != nullptr) {
            RefreshChildTree(m_selectedHwnd);
        }
        SetStatusMessage("Список вікон оновлено вручну.");
    }

    ImGui::SameLine();
    if (ImGui::Button("Експорт у CSV")) {
        ExportCurrentListToCsv();
    }

    ImGui::SameLine();
    ImGui::Checkbox("Автооновлення", &m_autoRefresh);

    // Блок відображення та перемикання SeDebugPrivilege у правій частині панелі
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();

    ImVec4 privColor = m_privilegeManager.IsDebugPrivilegeEnabled()
        ? ImVec4(0.35f, 0.88f, 0.45f, 1.00f)
        : (m_privilegeManager.IsRunningAsAdmin()
            ? ImVec4(0.95f, 0.78f, 0.28f, 1.00f)
            : ImVec4(0.92f, 0.45f, 0.38f, 1.00f));

    ImGui::TextColored(privColor, "%s", m_privilegeManager.GetStatusText().c_str());

    if (ImGui::IsItemHovered() && !m_privilegeManager.GetErrorDetails().empty()) {
        ImGui::SetTooltip("%s", m_privilegeManager.GetErrorDetails().c_str());
    }

    ImGui::SameLine();
    if (m_privilegeManager.IsDebugPrivilegeEnabled()) {
        if (ImGui::SmallButton("Вимкнути SeDebug")) {
            m_privilegeManager.DisableDebugPrivilege();
            RefreshWindowList();
            SetStatusMessage("Привілей SeDebugPrivilege вимкнено.");
        }
    }
    else {
        if (ImGui::SmallButton("Увімкнути SeDebug")) {
            if (m_privilegeManager.EnableDebugPrivilege()) {
                RefreshWindowList();
                SetStatusMessage("Привілей SeDebugPrivilege успішно активовано.");
            }
            else {
                SetStatusMessage(m_privilegeManager.GetErrorDetails(), true);
            }
        }
    }
}

void GuiRenderer::RenderFormatBuilder() {
    if (!ImGui::CollapsingHeader("Конструктор формату приписки до заголовків", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }

    TitleFormatSettings edited = m_settings;

    // Перший рядок: основні чекбокси полів
    ImGui::TextDisabled("Поля:");
    ImGui::SameLine();
    ImGui::Checkbox("HWND", &edited.showHwnd);
    ImGui::SameLine();
    ImGui::Checkbox("PID", &edited.showPid);
    ImGui::SameLine();
    ImGui::Checkbox("TID", &edited.showTid);
    ImGui::SameLine();
    ImGui::Checkbox("Process.exe", &edited.showProcessName);

    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    ImGui::Checkbox("HWND у HEX", &edited.hwndInHex);
    ImGui::SameLine();
    ImGui::Checkbox("Приписка на початку", &edited.putAtBeginning);

    // Другий рядок: дужки, роздільник та фільтри застосування
    ImGui::TextDisabled("Дужки:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    const char* bracketOptions[] = { "[ ... ]", "( ... )", "{ ... }" };
    ImGui::Combo("##BracketStyle", &edited.bracketStyle, bracketOptions, 3);

    ImGui::SameLine();
    ImGui::TextDisabled("Роздільник:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    ImGui::InputText("##SeparatorInput", edited.separator, sizeof(edited.separator));

    ImGui::SameLine();
    ImGui::Checkbox("Лише видимі", &edited.onlyVisible);
    ImGui::SameLine();
    ImGui::Checkbox("Без порожніх заголовків", &edited.skipEmptyTitles);
    ImGui::SameLine();
    ImGui::Checkbox("Не чіпати своє вікно", &edited.skipOwnWindow);

    // Якщо користувач змінив будь-яку галочку — миттєво оновлюємо заголовки наживо
    if (edited != m_settings) {
        m_settings = edited;
        if (m_hookManager.IsActive()) {
            m_hookManager.UpdateSettings(m_settings);
            RefreshWindowList();
        }
    }

    // Попередній перегляд результату
    std::string preview = TitleHookManager::BuildPreviewUtf8(m_settings);
    ImGui::TextDisabled("Приклад вигляду:");
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.48f, 0.80f, 1.00f, 1.00f), "%s", preview.c_str());
}

void GuiRenderer::RenderFilterBar() {
    ImGui::SetNextItemWidth(330.0f);
    if (ImGui::InputTextWithHint(
        "##SearchBox",
        "Пошук: заголовок, .exe, HWND, PID, TID, клас...",
        m_searchBuffer,
        sizeof(m_searchBuffer))) {
        RefreshWindowList();
    }

    ImGui::SameLine();
    if (ImGui::SmallButton("X")) {
        m_searchBuffer[0] = '\0';
        RefreshWindowList();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Очистити пошук");
    }

    ImGui::SameLine();
    if (ImGui::Checkbox("Показувати приховані вікна", &m_includeHiddenWindows)) {
        RefreshWindowList();
    }

    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    ImGui::Text(
        "Вікон: %zu / %zu  |  Змінено заголовків: %zu  |  Подій WinEvent: %llu",
        m_filteredIndices.size(),
        m_windows.size(),
        m_hookManager.GetModifiedCount(),
        static_cast<unsigned long long>(m_hookManager.GetEventsHandledCount())
    );
}

void GuiRenderer::RenderWindowTable(float tableHeight) {
    ImGuiTableFlags tableFlags =
        ImGuiTableFlags_Borders |
        ImGuiTableFlags_RowBg |
        ImGuiTableFlags_Resizable |
        ImGuiTableFlags_Reorderable |
        ImGuiTableFlags_ScrollY |
        ImGuiTableFlags_Sortable |
        ImGuiTableFlags_SizingStretchProp;

    if (!ImGui::BeginTable("WindowsInspectorTable", 8, tableFlags, ImVec2(0.0f, tableHeight))) {
        return;
    }

    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("HWND", ImGuiTableColumnFlags_WidthFixed, 96.0f, Col_Hwnd);
    ImGui::TableSetupColumn("Оригінальний заголовок", ImGuiTableColumnFlags_WidthStretch, 2.2f, Col_Title);
    ImGui::TableSetupColumn("Процес (.exe)", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_DefaultSort, 1.1f, Col_Process);
    ImGui::TableSetupColumn("PID", ImGuiTableColumnFlags_WidthFixed, 64.0f, Col_Pid);
    ImGui::TableSetupColumn("TID", ImGuiTableColumnFlags_WidthFixed, 64.0f, Col_Tid);
    ImGui::TableSetupColumn("Арх.", ImGuiTableColumnFlags_WidthFixed, 56.0f, Col_Arch);
    ImGui::TableSetupColumn("Клас вікна", ImGuiTableColumnFlags_WidthStretch, 1.1f, Col_Class);
    ImGui::TableSetupColumn("Стан", ImGuiTableColumnFlags_WidthFixed, 115.0f, Col_Status);
    ImGui::TableHeadersRow();

    // Обробка кліків по заголовках колонок для сортування
    if (ImGuiTableSortSpecs* sortSpecs = ImGui::TableGetSortSpecs()) {
        if (sortSpecs->SpecsDirty && sortSpecs->SpecsCount > 0) {
            const ImGuiTableColumnSortSpecs& spec = sortSpecs->Specs[0];
            m_sortColumnId = static_cast<int>(spec.ColumnUserID);
            m_sortAscending = (spec.SortDirection == ImGuiSortDirection_Ascending);
            ApplySorting();
            sortSpecs->SpecsDirty = false;
        }
    }

    // Використовуємо ListClipper, щоб навіть сотні прихованих вікон малювалися без просідань FPS
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(m_filteredIndices.size()));

    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const WindowInfo& info = m_windows[m_filteredIndices[static_cast<size_t>(row)]];
            ImGui::TableNextRow();
            ImGui::PushID(info.hwnd);

            bool isSelected = (info.hwnd == m_selectedHwnd);

            // Колонка 0: HWND + виділення всього рядка
            ImGui::TableSetColumnIndex(0);
            std::string hwndStr = StrUtil::FormatHwndUtf8(info.hwnd, true);
            if (ImGui::Selectable(hwndStr.c_str(), isSelected, ImGuiSelectableFlags_SpanAllColumns)) {
                m_selectedHwnd = info.hwnd;
                if (m_childTreeOwnerHwnd != info.hwnd) {
                    RefreshChildTree(info.hwnd);
                }
            }

            // ПКМ по будь-якому місцю рядка відкриває контекстне меню дій
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                m_selectedHwnd = info.hwnd;
            }
            RenderRowContextMenu(info);

            // Подвійний клік одразу підсвічує вікно червоною рамкою
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                StartHighlight(info.hwnd, 2000);
            }

            // Колонка 1: Оригінальний заголовок
            ImGui::TableSetColumnIndex(1);
            if (info.originalTitleUtf8.empty()) {
                ImGui::TextDisabled("<без заголовка>");
            }
            else {
                ImGui::TextUnformatted(SanitizeSingleLine(info.originalTitleUtf8, 95).c_str());
            }

            // Колонка 2: Процес
            ImGui::TableSetColumnIndex(2);
            if (info.accessDenied) {
                ImGui::TextColored(ImVec4(0.92f, 0.52f, 0.40f, 1.00f), "%s", info.exeNameUtf8.c_str());
            }
            else {
                ImGui::TextUnformatted(info.exeNameUtf8.c_str());
            }

            // Колонка 3: PID
            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%lu", info.pid);

            // Колонка 4: TID
            ImGui::TableSetColumnIndex(4);
            ImGui::Text("%lu", info.tid);

            // Колонка 5: Архітектура
            ImGui::TableSetColumnIndex(5);
            ImGui::TextUnformatted(ArchToString(info.arch));

            // Колонка 6: Клас вікна
            ImGui::TableSetColumnIndex(6);
            ImGui::TextUnformatted(SanitizeSingleLine(info.classNameUtf8, 50).c_str());

            // Колонка 7: Стан (мітки)
            ImGui::TableSetColumnIndex(7);
            std::string badge;
            if (info.isTitleModified) {
                badge += "Змінено";
            }
            if (info.isTopMost) {
                if (!badge.empty()) badge += " | ";
                badge += "TopMost";
            }
            if (!info.isVisible) {
                if (!badge.empty()) badge += " | ";
                badge += "Прих.";
            }
            if (info.isMinimized) {
                if (!badge.empty()) badge += " | ";
                badge += "Згорн.";
            }

            if (info.isTitleModified) {
                ImGui::TextColored(ImVec4(0.38f, 0.88f, 0.52f, 1.00f), "%s", badge.c_str());
            }
            else if (!badge.empty()) {
                ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.35f, 1.00f), "%s", badge.c_str());
            }
            else {
                ImGui::TextDisabled("Звичайне");
            }

            ImGui::PopID();
        }
    }

    ImGui::EndTable();
}

void GuiRenderer::RenderRowContextMenu(const WindowInfo& info) {
    if (!ImGui::BeginPopupContextItem("##RowCtxMenu")) {
        return;
    }

    std::string hwndHex = StrUtil::FormatHwndUtf8(info.hwnd, true);
    ImGui::TextDisabled("%s (%s)", info.exeNameUtf8.c_str(), hwndHex.c_str());
    ImGui::Separator();

    if (ImGui::MenuItem("Підсвітити вікно червоною рамкою (2 с)")) {
        StartHighlight(info.hwnd, 2000);
    }

    if (ImGui::MenuItem("Показати дерево дочірніх вікон")) {
        m_selectedHwnd = info.hwnd;
        RefreshChildTree(info.hwnd);
    }

    ImGui::Separator();

    if (info.isTitleModified) {
        if (ImGui::MenuItem("Повернути оригінальний заголовок")) {
            if (m_hookManager.RestoreSingleWindow(info.hwnd)) {
                RefreshWindowList();
                SetStatusMessage("Відновлено заголовок вікна " + hwndHex);
            }
        }
    }
    else {
        if (ImGui::MenuItem("Додати приписку до цього вікна")) {
            if (m_hookManager.ApplyToSingleWindow(info.hwnd)) {
                RefreshWindowList();
                SetStatusMessage("Приписку додано до вікна " + hwndHex);
            }
            else {
                SetStatusMessage("Не вдалося змінити заголовок вікна " + hwndHex + " (можливо, потрібен запуск від адміністратора).", true);
            }
        }
    }

    ImGui::Separator();

    if (ImGui::MenuItem("Поверх усіх вікон (TopMost)", nullptr, info.isTopMost)) {
        if (ProcessInspector::SetWindowTopMost(info.hwnd, !info.isTopMost)) {
            RefreshWindowList();
            SetStatusMessage(std::string("Режим TopMost ") + (!info.isTopMost ? "увімкнено" : "вимкнено") + " для " + hwndHex);
        }
        else {
            SetStatusMessage("Не вдалося змінити TopMost (недостатньо прав).", true);
        }
    }

    if (ImGui::MenuItem("Вивести на передній план")) {
        ProcessInspector::FocusWindow(info.hwnd);
    }

    if (ImGui::MenuItem("Згорнути")) {
        ProcessInspector::MinimizeWindow(info.hwnd);
        RefreshWindowList();
    }

    if (ImGui::MenuItem("Розгорнути на весь екран")) {
        ProcessInspector::MaximizeWindow(info.hwnd);
        RefreshWindowList();
    }

    if (ImGui::MenuItem("Відновити звичайний розмір")) {
        ProcessInspector::RestoreWindow(info.hwnd);
        RefreshWindowList();
    }

    ImGui::Separator();

    if (ImGui::MenuItem("Копіювати HWND")) {
        ImGui::SetClipboardText(hwndHex.c_str());
        SetStatusMessage("Скопійовано у буфер обміну: " + hwndHex);
    }

    if (ImGui::MenuItem("Копіювати PID")) {
        std::string pidStr = std::to_string(info.pid);
        ImGui::SetClipboardText(pidStr.c_str());
        SetStatusMessage("Скопійовано PID: " + pidStr);
    }

    if (!info.fullPathUtf8.empty() && ImGui::MenuItem("Копіювати шлях до .exe")) {
        ImGui::SetClipboardText(info.fullPathUtf8.c_str());
        SetStatusMessage("Шлях до виконуваного файлу скопійовано.");
    }

    ImGui::Separator();

    if (ImGui::MenuItem("Закрити вікно (WM_CLOSE)")) {
        ProcessInspector::CloseWindowGracefully(info.hwnd);
        SetStatusMessage("Надіслано WM_CLOSE вікну " + hwndHex);
    }

    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.38f, 0.35f, 1.00f));
    if (ImGui::MenuItem("Завершити процес (TerminateProcess)...")) {
        m_pendingTerminatePid = info.pid;
        m_pendingTerminateName = info.exeNameUtf8;
        m_openTerminateModal = true;
    }
    ImGui::PopStyleColor();

    ImGui::EndPopup();
}

void GuiRenderer::RenderBottomInspector() {
    float availY = ImGui::GetContentRegionAvail().y - 26.0f;
    if (availY < 140.0f) {
        availY = 140.0f;
    }

    const WindowInfo* selected = FindWindowByHwnd(m_selectedHwnd);

    ImGui::BeginChild("BottomInspectorPane", ImVec2(0.0f, availY), true);

    if (ImGui::BeginTabBar("InspectorTabs")) {
        if (ImGui::BeginTabItem("Деталі обраного вікна")) {
            RenderDetailsTab(selected);
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Дерево дочірніх вікон (Spy++)")) {
            RenderChildTreeTab(selected);
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Журнал подій (WinEvent)")) {
            RenderEventLogTab();
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    ImGui::EndChild();
}

void GuiRenderer::RenderDetailsTab(const WindowInfo* selected) {
    if (selected == nullptr) {
        ImGui::Spacing();
        ImGui::TextDisabled("Оберіть будь-який рядок у таблиці зверху, щоб побачити повні технічні характеристики вікна.");
        ImGui::TextDisabled("Порада: подвійний клік по рядку підсвічує вікно червоною рамкою, а ПКМ відкриває меню керування.");
        return;
    }

    // Панель швидких дій для обраного вікна
    if (ImGui::SmallButton("Підсвітити рамкою")) {
        StartHighlight(selected->hwnd, 2000);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(selected->isTopMost ? "Зняти TopMost" : "Поверх усіх (TopMost)")) {
        ProcessInspector::SetWindowTopMost(selected->hwnd, !selected->isTopMost);
        RefreshWindowList();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Фокус")) {
        ProcessInspector::FocusWindow(selected->hwnd);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Згорнути")) {
        ProcessInspector::MinimizeWindow(selected->hwnd);
        RefreshWindowList();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Розгорнути")) {
        ProcessInspector::MaximizeWindow(selected->hwnd);
        RefreshWindowList();
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.16f, 0.16f, 1.00f));
    if (ImGui::SmallButton("Завершити процес")) {
        m_pendingTerminatePid = selected->pid;
        m_pendingTerminateName = selected->exeNameUtf8;
        m_openTerminateModal = true;
    }
    ImGui::PopStyleColor();

    ImGui::Separator();

    // Дві колонки характеристик вікна
    if (ImGui::BeginTable("WindowDetailsGrid", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);

        ImGui::Text("HWND: %s (dec: %llu)",
            StrUtil::FormatHwndUtf8(selected->hwnd, true).c_str(),
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(selected->hwnd)));
        ImGui::Text("PID / TID: %lu / %lu", selected->pid, selected->tid);
        ImGui::Text("Процес: %s (%s)", selected->exeNameUtf8.c_str(), ArchToString(selected->arch));
        ImGui::Text("Пріоритет процесу: %s", PriorityToString(selected->priorityClass));
        ImGui::Text("Клас вікна: %s", selected->classNameUtf8.c_str());

        int width = selected->rect.right - selected->rect.left;
        int height = selected->rect.bottom - selected->rect.top;
        ImGui::Text("Координати RECT: (%ld, %ld) — %d x %d px",
            selected->rect.left, selected->rect.top, width, height);

        ImGui::TableSetColumnIndex(1);

        ImGui::TextWrapped("Оригінальний заголовок: %s",
            selected->originalTitleUtf8.empty() ? "<порожній>" : selected->originalTitleUtf8.c_str());
        ImGui::TextWrapped("Поточний заголовок: %s",
            selected->currentTitleUtf8.empty() ? "<порожній>" : selected->currentTitleUtf8.c_str());
        ImGui::TextWrapped("Повний шлях: %s",
            selected->fullPathUtf8.empty() ? "<недоступно>" : selected->fullPathUtf8.c_str());

        ImGui::EndTable();
    }

    ImGui::Separator();

    // Розшифровка бітових масок GWL_STYLE і GWL_EXSTYLE
    std::string styleDecoded = ProcessInspector::DecodeWindowStyles(selected->style);
    std::string exStyleDecoded = ProcessInspector::DecodeWindowExStyles(selected->exStyle);

    ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.00f, 1.00f), "GWL_STYLE (0x%08llX):",
        static_cast<unsigned long long>(static_cast<uint32_t>(selected->style)));
    ImGui::SameLine();
    ImGui::TextWrapped("%s", styleDecoded.c_str());

    ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.00f, 1.00f), "GWL_EXSTYLE (0x%08llX):",
        static_cast<unsigned long long>(static_cast<uint32_t>(selected->exStyle)));
    ImGui::SameLine();
    ImGui::TextWrapped("%s", exStyleDecoded.c_str());
}

void GuiRenderer::RenderChildTreeTab(const WindowInfo* selected) {
    if (selected == nullptr) {
        ImGui::TextDisabled("Оберіть вікно у верхній таблиці для побудови дерева його дочірніх елементів.");
        return;
    }

    if (m_childTreeOwnerHwnd != selected->hwnd) {
        RefreshChildTree(selected->hwnd);
    }

    ImGui::Text("Кореневе вікно: %s — %s",
        StrUtil::FormatHwndUtf8(selected->hwnd, true).c_str(),
        selected->exeNameUtf8.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Оновити дерево")) {
        RefreshChildTree(selected->hwnd);
    }

    ImGui::Separator();

    if (m_childTree.empty()) {
        ImGui::TextDisabled("Дочірніх Win32-вікон не знайдено (багато сучасних UWP/Chromium/DirectX програм малюють елементи всередині одного полотна).");
        return;
    }

    // Ділимо вкладку на дерево зліва та картку обраного дочірнього елемента справа
    float availWidth = ImGui::GetContentRegionAvail().x;
    ImGui::BeginChild("ChildTreeLeft", ImVec2(availWidth * 0.62f, 0.0f), true);
    for (const auto& node : m_childTree) {
        RenderChildNodeRecursive(node);
    }
    ImGui::EndChild();

    ImGui::SameLine();

    ImGui::BeginChild("ChildTreeRight", ImVec2(0.0f, 0.0f), true);
    if (!m_hasSelectedChild) {
        ImGui::TextDisabled("Клікніть по елементу у дереві зліва, щоб переглянути його властивості.");
    }
    else {
        ImGui::Text("HWND: %s", StrUtil::FormatHwndUtf8(m_selectedChildCopy.hwnd, true).c_str());
        ImGui::Text("Клас: %s", m_selectedChildCopy.classNameUtf8.c_str());
        ImGui::Text("Control ID: %d", m_selectedChildCopy.controlId);
        ImGui::Text("PID / TID: %lu / %lu", m_selectedChildCopy.pid, m_selectedChildCopy.tid);
        ImGui::Text("Видимість: %s", m_selectedChildCopy.isVisible ? "Видимий" : "Прихований");
        ImGui::TextWrapped("Текст: %s",
            m_selectedChildCopy.textUtf8.empty() ? "<порожній>" : m_selectedChildCopy.textUtf8.c_str());
        ImGui::Text("GWL_STYLE: 0x%08llX",
            static_cast<unsigned long long>(static_cast<uint32_t>(m_selectedChildCopy.style)));
        ImGui::Text("GWL_EXSTYLE: 0x%08llX",
            static_cast<unsigned long long>(static_cast<uint32_t>(m_selectedChildCopy.exStyle)));

        ImGui::Spacing();
        if (ImGui::SmallButton("Підсвітити дочірній елемент")) {
            StartHighlight(m_selectedChildCopy.hwnd, 1800);
        }
    }
    ImGui::EndChild();
}

void GuiRenderer::RenderChildNodeRecursive(const ChildWindowInfo& node) {
    ImGuiTreeNodeFlags flags =
        ImGuiTreeNodeFlags_OpenOnArrow |
        ImGuiTreeNodeFlags_SpanAvailWidth;

    if (node.children.empty()) {
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    }
    if (node.hwnd == m_selectedChildHwnd) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }

    std::string label = StrUtil::FormatHwndUtf8(node.hwnd, true) + " [" + node.classNameUtf8 + "]";
    if (!node.textUtf8.empty()) {
        label += " \"" + SanitizeSingleLine(node.textUtf8, 45) + "\"";
    }
    if (!node.isVisible) {
        label += " (прихований)";
    }

    ImGui::PushID(node.hwnd);
    bool opened = ImGui::TreeNodeEx(label.c_str(), flags);
    if (ImGui::IsItemClicked()) {
        m_selectedChildHwnd = node.hwnd;
        m_selectedChildCopy = node;
        m_selectedChildCopy.children.clear();
        m_hasSelectedChild = true;
    }

    if (opened && !node.children.empty()) {
        for (const auto& child : node.children) {
            RenderChildNodeRecursive(child);
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void GuiRenderer::RenderEventLogTab() {
    const auto& log = m_hookManager.GetEventLog();

    ImGui::Text("Записів у буфері: %zu (усього оброблено подій: %llu)",
        log.size(),
        static_cast<unsigned long long>(m_hookManager.GetEventsHandledCount()));
    ImGui::SameLine();
    if (ImGui::SmallButton("Очистити журнал")) {
        m_hookManager.ClearEventLog();
    }

    ImGui::Separator();

    ImGui::BeginChild("EventLogScrollArea", ImVec2(0.0f, 0.0f), false);
    if (log.empty()) {
        ImGui::TextDisabled("Журнал порожній. Запустіть перехоплення, щоб бачити події CREATE / RENAME / DESTROY у реальному часі.");
    }
    else {
        for (const std::string& entry : log) {
            ImGui::TextUnformatted(entry.c_str());
        }
    }
    ImGui::EndChild();
}

void GuiRenderer::RenderTerminateModal() {
    if (m_openTerminateModal) {
        ImGui::OpenPopup("Підтвердження завершення процесу");
        m_openTerminateModal = false;
    }

    if (ImGui::BeginPopupModal("Підтвердження завершення процесу", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Ви дійсно хочете примусово завершити процес:");
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(1.00f, 0.48f, 0.42f, 1.00f), "%s (PID: %lu)",
            m_pendingTerminateName.c_str(), m_pendingTerminatePid);
        ImGui::Spacing();
        ImGui::TextDisabled("Усі незбережені дані в цьому процесі буде втрачено.");
        ImGui::Separator();

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.70f, 0.18f, 0.18f, 1.00f));
        if (ImGui::Button("Завершити", ImVec2(120.0f, 0.0f))) {
            DWORD errCode = 0;
            if (ProcessInspector::TerminateWindowProcess(m_pendingTerminatePid, &errCode)) {
                SetStatusMessage("Процес " + m_pendingTerminateName + " (PID " + std::to_string(m_pendingTerminatePid) + ") завершено.");
                RefreshWindowList();
            }
            else {
                SetStatusMessage("Не вдалося завершити процес (код Win32: " + std::to_string(errCode) + ").", true);
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor();

        ImGui::SameLine();
        if (ImGui::Button("Скасувати", ImVec2(120.0f, 0.0f))) {
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }
}

void GuiRenderer::RenderStatusBar() {
    ImGui::Spacing();
    ImGui::Separator();
    if (m_statusIsError) {
        ImGui::TextColored(ImVec4(0.96f, 0.45f, 0.40f, 1.00f), "Помилка: %s", m_statusMessage.c_str());
    }
    else {
        ImGui::TextColored(ImVec4(0.72f, 0.86f, 0.96f, 1.00f), "Статус: %s", m_statusMessage.c_str());
    }
}

void GuiRenderer::StartHighlight(HWND hwnd, DWORD durationMs) {
    ClearActiveHighlight();

    if (hwnd == nullptr || !IsWindow(hwnd)) {
        SetStatusMessage("Вікно вже не існує — неможливо підсвітити.", true);
        return;
    }

    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) {
        SetStatusMessage("Вікно згорнуте або приховане — спочатку розгорніть його для підсвічування.", true);
        return;
    }

    RECT drawnRect{};
    if (ProcessInspector::DrawHighlightFrame(hwnd, &drawnRect, 4)) {
        m_highlightActive = true;
        m_highlightHwnd = hwnd;
        m_lastHighlightRect = drawnRect;
        ULONGLONG now = GetTickCount64();
        m_highlightEndTick = now + durationMs;
        m_lastHighlightDrawTick = now;
        SetStatusMessage("Підсвічено вікно " + StrUtil::FormatHwndUtf8(hwnd, true) + " червоною рамкою.");
    }
    else {
        SetStatusMessage("Не вдалося намалювати рамку поверх обраного вікна.", true);
    }
}

void GuiRenderer::UpdateHighlight() {
    if (!m_highlightActive) {
        return;
    }

    ULONGLONG now = GetTickCount64();
    if (now >= m_highlightEndTick || !IsWindow(m_highlightHwnd)) {
        ClearActiveHighlight();
        return;
    }

    // Періодично підмальовуємо рамку, щоб DWM або саме вікно не затерли її раніше часу
    if (now - m_lastHighlightDrawTick >= 70) {
        RECT newRect{};
        if (ProcessInspector::DrawHighlightFrame(m_highlightHwnd, &newRect, 4)) {
            if (newRect.left != m_lastHighlightRect.left ||
                newRect.top != m_lastHighlightRect.top ||
                newRect.right != m_lastHighlightRect.right ||
                newRect.bottom != m_lastHighlightRect.bottom) {
                ProcessInspector::ClearHighlightFrame(m_lastHighlightRect, nullptr);
                m_lastHighlightRect = newRect;
            }
            m_lastHighlightDrawTick = now;
        }
    }
}

void GuiRenderer::ClearActiveHighlight() {
    if (!m_highlightActive) {
        return;
    }

    ProcessInspector::ClearHighlightFrame(m_lastHighlightRect, m_highlightHwnd);
    m_highlightActive = false;
    m_highlightHwnd = nullptr;
    m_lastHighlightRect = RECT{ 0, 0, 0, 0 };
}

bool GuiRenderer::ExportCurrentListToCsv() {
    std::wstring filePath;
    if (!ShowSaveCsvDialog(GetActiveWindow(), filePath)) {
        return false;
    }

    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        SetStatusMessage("Не вдалося створити CSV-файл для запису.", true);
        return false;
    }

    // Пишемо UTF-8 BOM, щоб Microsoft Excel коректно відображав українські символи
    const unsigned char utf8Bom[3] = { 0xEF, 0xBB, 0xBF };
    out.write(reinterpret_cast<const char*>(utf8Bom), 3);

    out << "HWND,OriginalTitle,CurrentTitle,Process,PID,TID,Architecture,Priority,ClassName,StyleHex,ExStyleHex,FullPath\n";

    for (size_t idx : m_filteredIndices) {
        const WindowInfo& w = m_windows[idx];
        char styleBuf[32] = {};
        char exStyleBuf[32] = {};
        std::snprintf(styleBuf, sizeof(styleBuf), "0x%08llX", static_cast<unsigned long long>(static_cast<uint32_t>(w.style)));
        std::snprintf(exStyleBuf, sizeof(exStyleBuf), "0x%08llX", static_cast<unsigned long long>(static_cast<uint32_t>(w.exStyle)));

        out << EscapeCsvField(StrUtil::FormatHwndUtf8(w.hwnd, true)) << ','
            << EscapeCsvField(w.originalTitleUtf8) << ','
            << EscapeCsvField(w.currentTitleUtf8) << ','
            << EscapeCsvField(w.exeNameUtf8) << ','
            << w.pid << ','
            << w.tid << ','
            << EscapeCsvField(ArchToString(w.arch)) << ','
            << EscapeCsvField(PriorityToString(w.priorityClass)) << ','
            << EscapeCsvField(w.classNameUtf8) << ','
            << EscapeCsvField(styleBuf) << ','
            << EscapeCsvField(exStyleBuf) << ','
            << EscapeCsvField(w.fullPathUtf8) << '\n';
    }

    out.close();
    SetStatusMessage("Експортовано " + std::to_string(m_filteredIndices.size()) + " записів у " + StrUtil::WideToUtf8(filePath));
    return true;
}

std::string GuiRenderer::EscapeCsvField(const std::string& field) {
    std::string escaped = "\"";
    for (char c : field) {
        if (c == '"') {
            escaped += "\"\"";
        }
        else if (c == '\r' || c == '\n') {
            escaped.push_back(' ');
        }
        else {
            escaped.push_back(c);
        }
    }
    escaped.push_back('"');
    return escaped;
}

bool GuiRenderer::ContainsCaseInsensitive(const std::string& text, const std::string& query) {
    if (query.empty()) {
        return true;
    }
    std::string lowerText = ToLowerAscii(text);
    std::string lowerQuery = ToLowerAscii(query);
    return lowerText.find(lowerQuery) != std::string::npos;
}

const WindowInfo* GuiRenderer::FindWindowByHwnd(HWND hwnd) const {
    if (hwnd == nullptr) {
        return nullptr;
    }
    for (const auto& w : m_windows) {
        if (w.hwnd == hwnd) {
            return &w;
        }
    }
    return nullptr;
}

void GuiRenderer::SetStatusMessage(const std::string& msg, bool isError) {
    m_statusMessage = msg;
    m_statusIsError = isError;
}