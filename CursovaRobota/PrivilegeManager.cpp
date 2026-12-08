#include "PrivilegeManager.h"
#include <vector>

namespace {
    // Явно тримаємо wide-рядок, щоб не залежати від макросу UNICODE
    constexpr LPCWSTR kDebugPrivilegeName = L"SeDebugPrivilege";
}

PrivilegeManager::PrivilegeManager() {
    RefreshStatus();
}

void PrivilegeManager::RefreshStatus() {
    m_isAdmin = CheckAdminMembership();
    m_debugPrivilegeEnabled = QueryPrivilegeState(kDebugPrivilegeName);
    UpdateStatusStrings();
}

bool PrivilegeManager::EnableDebugPrivilege() {
    m_isAdmin = CheckAdminMembership();
    bool ok = SetPrivilege(kDebugPrivilegeName, true);
    m_debugPrivilegeEnabled = QueryPrivilegeState(kDebugPrivilegeName);
    UpdateStatusStrings();
    return ok && m_debugPrivilegeEnabled;
}

bool PrivilegeManager::DisableDebugPrivilege() {
    m_isAdmin = CheckAdminMembership();
    bool ok = SetPrivilege(kDebugPrivilegeName, false);
    m_debugPrivilegeEnabled = QueryPrivilegeState(kDebugPrivilegeName);
    UpdateStatusStrings();
    return ok && !m_debugPrivilegeEnabled;
}

bool PrivilegeManager::SetPrivilege(LPCWSTR privilegeName, bool enable) {
    m_lastErrorCode = ERROR_SUCCESS;
    m_errorDetails.clear();

    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        m_lastErrorCode = GetLastError();
        m_errorDetails = "Не вдалося відкрити токен процесу: " + FormatWin32Error(m_lastErrorCode);
        return false;
    }

    LUID luid{};
    if (!LookupPrivilegeValueW(nullptr, privilegeName, &luid)) {
        m_lastErrorCode = GetLastError();
        m_errorDetails = "Не вдалося знайти LUID для SeDebugPrivilege: " + FormatWin32Error(m_lastErrorCode);
        CloseHandle(hToken);
        return false;
    }

    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = enable ? SE_PRIVILEGE_ENABLED : 0;

    // Скидаємо попередню помилку перед викликом AdjustTokenPrivileges
    SetLastError(ERROR_SUCCESS);
    BOOL adjusted = AdjustTokenPrivileges(
        hToken,
        FALSE,
        &tp,
        sizeof(TOKEN_PRIVILEGES),
        nullptr,
        nullptr
    );
    DWORD err = GetLastError();
    CloseHandle(hToken);

    if (!adjusted) {
        m_lastErrorCode = err;
        m_errorDetails = "Помилка AdjustTokenPrivileges: " + FormatWin32Error(err);
        return false;
    }

    // Важливий нюанс WinAPI: AdjustTokenPrivileges повертає TRUE навіть якщо
    // привілею немає в токені, але виставляє ERROR_NOT_ALL_ASSIGNED.
    if (err == ERROR_NOT_ALL_ASSIGNED) {
        m_lastErrorCode = err;
        m_errorDetails = "Привілей недоступний у поточному токені (запустіть програму від імені адміністратора).";
        return false;
    }

    return true;
}

bool PrivilegeManager::QueryPrivilegeState(LPCWSTR privilegeName) const {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
        return false;
    }

    LUID targetLuid{};
    if (!LookupPrivilegeValueW(nullptr, privilegeName, &targetLuid)) {
        CloseHandle(hToken);
        return false;
    }

    DWORD requiredSize = 0;
    GetTokenInformation(hToken, TokenPrivileges, nullptr, 0, &requiredSize);
    if (requiredSize == 0) {
        CloseHandle(hToken);
        return false;
    }

    std::vector<BYTE> buffer(requiredSize);
    if (!GetTokenInformation(hToken, TokenPrivileges, buffer.data(), requiredSize, &requiredSize)) {
        CloseHandle(hToken);
        return false;
    }

    CloseHandle(hToken);

    const auto* privileges = reinterpret_cast<const TOKEN_PRIVILEGES*>(buffer.data());
    for (DWORD i = 0; i < privileges->PrivilegeCount; ++i) {
        const LUID_AND_ATTRIBUTES& entry = privileges->Privileges[i];
        if (entry.Luid.LowPart == targetLuid.LowPart &&
            entry.Luid.HighPart == targetLuid.HighPart) {
            return (entry.Attributes & SE_PRIVILEGE_ENABLED) != 0;
        }
    }

    return false;
}

bool PrivilegeManager::CheckAdminMembership() const {
    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    PSID adminGroupSid = nullptr;
    BOOL isMember = FALSE;

    if (AllocateAndInitializeSid(
        &ntAuthority,
        2,
        SECURITY_BUILTIN_DOMAIN_RID,
        DOMAIN_ALIAS_RID_ADMINS,
        0, 0, 0, 0, 0, 0,
        &adminGroupSid)) {
        if (!CheckTokenMembership(nullptr, adminGroupSid, &isMember)) {
            isMember = FALSE;
        }
        FreeSid(adminGroupSid);
    }

    return isMember == TRUE;
}

void PrivilegeManager::UpdateStatusStrings() {
    if (m_debugPrivilegeEnabled) {
        m_statusText = "SeDebugPrivilege: АКТИВНИЙ (Адміністратор)";
    }
    else if (m_isAdmin) {
        m_statusText = "SeDebugPrivilege: ВИМКНЕНО (є права Адміністратора)";
    }
    else {
        m_statusText = "SeDebugPrivilege: НЕДОСТУПНИЙ (звичайні права користувача)";
    }
}

std::string PrivilegeManager::FormatWin32Error(DWORD errorCode) {
    if (errorCode == ERROR_SUCCESS) {
        return "Без помилок";
    }

    LPWSTR msgBuffer = nullptr;
    DWORD chars = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        errorCode,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&msgBuffer),
        0,
        nullptr
    );

    std::string result;
    if (chars > 0 && msgBuffer != nullptr) {
        std::wstring wideMsg(msgBuffer, chars);
        // Прибираємо зайві переноси рядків у кінці системного повідомлення
        while (!wideMsg.empty() && (wideMsg.back() == L'\r' || wideMsg.back() == L'\n' || wideMsg.back() == L' ')) {
            wideMsg.pop_back();
        }
        result = StrUtil::WideToUtf8(wideMsg) + " (код " + std::to_string(errorCode) + ")";
        LocalFree(msgBuffer);
    }
    else {
        result = "Системна помилка #" + std::to_string(errorCode);
    }

    return result;
}