#pragma once

#include "WindowData.h"
#include <string>

// Клас відповідає за перевірку прав адміністратора та ввімкнення SeDebugPrivilege,
// щоб програма могла читати дані захищених і системних процесів.
class PrivilegeManager {
public:
    PrivilegeManager();

    // Увімкнути або вимкнути SeDebugPrivilege для поточного процесу
    bool EnableDebugPrivilege();
    bool DisableDebugPrivilege();

    // Перевірити фактичний стан прав і токену заново
    void RefreshStatus();

    bool IsDebugPrivilegeEnabled() const { return m_debugPrivilegeEnabled; }
    bool IsRunningAsAdmin() const { return m_isAdmin; }
    DWORD GetLastErrorCode() const { return m_lastErrorCode; }

    // Тексти в UTF-8 для панелі стану та підказок у Dear ImGui
    const std::string& GetStatusText() const { return m_statusText; }
    const std::string& GetErrorDetails() const { return m_errorDetails; }

private:
    bool SetPrivilege(LPCWSTR privilegeName, bool enable);
    bool QueryPrivilegeState(LPCWSTR privilegeName) const;
    bool CheckAdminMembership() const;
    void UpdateStatusStrings();
    static std::string FormatWin32Error(DWORD errorCode);

    bool m_isAdmin = false;
    bool m_debugPrivilegeEnabled = false;
    DWORD m_lastErrorCode = ERROR_SUCCESS;

    std::string m_statusText;
    std::string m_errorDetails;
};