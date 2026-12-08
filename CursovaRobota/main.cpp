#include "WindowData.h"
#include "PrivilegeManager.h"
#include "ProcessInspector.h"
#include "TitleHookManager.h"
#include "GuiRenderer.h"

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

#include <d3d11.h>
#include <dxgi.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

// Оголошення стандартного обробника Win32-повідомлень із бекенду Dear ImGui
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND hWnd,
    UINT msg,
    WPARAM wParam,
    LPARAM lParam
);

namespace {

    // Глобальні ресурси DirectX 11
    ID3D11Device* g_pd3dDevice = nullptr;
    ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
    IDXGISwapChain* g_pSwapChain = nullptr;
    ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;

    UINT g_resizeWidth = 0;
    UINT g_resizeHeight = 0;
    bool g_swapChainOccluded = false;

    void CreateRenderTarget() {
        ID3D11Texture2D* pBackBuffer = nullptr;
        if (SUCCEEDED(g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer))) && pBackBuffer != nullptr) {
            g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
            pBackBuffer->Release();
        }
    }

    void CleanupRenderTarget() {
        if (g_mainRenderTargetView != nullptr) {
            g_mainRenderTargetView->Release();
            g_mainRenderTargetView = nullptr;
        }
    }

    bool CreateDeviceD3D(HWND hWnd) {
        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferCount = 2;
        sd.BufferDesc.Width = 0;
        sd.BufferDesc.Height = 0;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferDesc.RefreshRate.Numerator = 60;
        sd.BufferDesc.RefreshRate.Denominator = 1;
        sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = hWnd;
        sd.SampleDesc.Count = 1;
        sd.SampleDesc.Quality = 0;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

        UINT createDeviceFlags = 0;
        D3D_FEATURE_LEVEL featureLevel{};
        const D3D_FEATURE_LEVEL featureLevelArray[2] = {
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_0
        };

        HRESULT hr = D3D11CreateDeviceAndSwapChain(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            createDeviceFlags,
            featureLevelArray,
            2,
            D3D11_SDK_VERSION,
            &sd,
            &g_pSwapChain,
            &g_pd3dDevice,
            &featureLevel,
            &g_pd3dDeviceContext
        );

        // Резервний програмний драйвер WARP, якщо відеодрайвер недоступний (наприклад, у ВМ)
        if (hr == DXGI_ERROR_UNSUPPORTED) {
            hr = D3D11CreateDeviceAndSwapChain(
                nullptr,
                D3D_DRIVER_TYPE_WARP,
                nullptr,
                createDeviceFlags,
                featureLevelArray,
                2,
                D3D11_SDK_VERSION,
                &sd,
                &g_pSwapChain,
                &g_pd3dDevice,
                &featureLevel,
                &g_pd3dDeviceContext
            );
        }

        if (FAILED(hr)) {
            return false;
        }

        CreateRenderTarget();
        return true;
    }

    void CleanupDeviceD3D() {
        CleanupRenderTarget();
        if (g_pSwapChain != nullptr) {
            g_pSwapChain->Release();
            g_pSwapChain = nullptr;
        }
        if (g_pd3dDeviceContext != nullptr) {
            g_pd3dDeviceContext->Release();
            g_pd3dDeviceContext = nullptr;
        }
        if (g_pd3dDevice != nullptr) {
            g_pd3dDevice->Release();
            g_pd3dDevice = nullptr;
        }
    }

    bool FileExistsA(const char* path) {
        DWORD attrs = GetFileAttributesA(path);
        return (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0);
    }

    // Підвантаження системного шрифту з підтримкою української кирилиці
    void LoadCyrillicUiFont(ImGuiIO& io) {
        const char* candidates[] = {
            "C:\\Windows\\Fonts\\segoeui.ttf",
            "C:\\Windows\\Fonts\\arial.ttf",
            "C:\\Windows\\Fonts\\tahoma.ttf"
        };

        const char* chosenFont = nullptr;
        for (const char* path : candidates) {
            if (FileExistsA(path)) {
                chosenFont = path;
                break;
            }
        }

        if (chosenFont == nullptr) {
            io.Fonts->AddFontDefault();
            return;
        }

#if IMGUI_VERSION_NUM >= 19200
        // У нових версіях Dear ImGui (1.92+) атлас шрифтів динамічний і підхоплює кирилицю автоматично
        io.Fonts->AddFontFromFileTTF(chosenFont, 17.0f);
#else
        // Для старіших версій ImGui явно вказуємо діапазони: латиниця + українська кирилиця + тире/лапки
        static const ImWchar kCyrillicRanges[] = {
            0x0020, 0x00FF,
            0x0400, 0x052F,
            0x2010, 0x2027,
            0
        };
        io.Fonts->AddFontFromFileTTF(chosenFont, 17.0f, nullptr, kCyrillicRanges);
#endif
    }

    LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) {
            return TRUE;
        }

        switch (msg) {
        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) {
                return 0;
            }
            g_resizeWidth = static_cast<UINT>(LOWORD(lParam));
            g_resizeHeight = static_cast<UINT>(HIWORD(lParam));
            return 0;

        case WM_SYSCOMMAND:
            // Вимикаємо меню ALT, щоб не перехоплювало фокус у Dear ImGui
            if ((wParam & 0xfff0) == SC_KEYMENU) {
                return 0;
            }
            break;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        default:
            break;
        }

        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

} // namespace

int WINAPI wWinMain(
    HINSTANCE hInstance,
    HINSTANCE /*hPrevInstance*/,
    PWSTR /*lpCmdLine*/,
    int /*nCmdShow*/
) {
    ImGui_ImplWin32_EnableDpiAwareness();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WindowTitleInspectorClass";

    if (!RegisterClassExW(&wc)) {
        MessageBoxW(nullptr, L"Не вдалося зареєструвати клас вікна Win32.", L"Помилка запуску", MB_ICONERROR);
        return 1;
    }

    HWND hwnd = CreateWindowW(
        wc.lpszClassName,
        L"Інспектор вікон Windows — HWND / PID / TID",
        WS_OVERLAPPEDWINDOW,
        100, 80,
        1320, 820,
        nullptr,
        nullptr,
        wc.hInstance,
        nullptr
    );

    if (hwnd == nullptr) {
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        MessageBoxW(nullptr, L"Не вдалося ініціалізувати DirectX 11.", L"Помилка графіки", MB_ICONERROR);
        return 1;
    }

    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    // Ініціалізація Dear ImGui
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr; // не створюємо зайвий файл imgui.ini поруч із .exe

    LoadCyrillicUiFont(io);

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    // Створюємо основні системні модулі курсового проєкту
    PrivilegeManager privilegeManager;
    // Якщо програма запущена від імені адміністратора, одразу активуємо SeDebugPrivilege
    if (privilegeManager.IsRunningAsAdmin()) {
        privilegeManager.EnableDebugPrivilege();
    }

    ProcessInspector inspector;
    TitleHookManager hookManager(inspector);
    hookManager.SetOwnWindow(hwnd);

    GuiRenderer gui(privilegeManager, inspector, hookManager);
    gui.ApplyTheme();

    const float clearColor[4] = { 0.10f, 0.11f, 0.13f, 1.00f };
    bool done = false;

    // Головний цикл обробки повідомлень Windows і рендерингу ImGui
    while (!done) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) {
                done = true;
            }
        }
        if (done) {
            break;
        }

        // Якщо вікно згорнуте, не навантажуємо відеокарту, але цикл повідомлень (і WinEvent-хуки) працює далі
        if (IsIconic(hwnd)) {
            Sleep(25);
            continue;
        }

        if (g_swapChainOccluded && g_pSwapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) {
            Sleep(15);
            continue;
        }
        g_swapChainOccluded = false;

        // Перебудова буфера рендерингу після зміни розміру вікна
        if (g_resizeWidth != 0 && g_resizeHeight != 0) {
            CleanupRenderTarget();
            g_pSwapChain->ResizeBuffers(0, g_resizeWidth, g_resizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            g_resizeWidth = 0;
            g_resizeHeight = 0;
            CreateRenderTarget();
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        gui.RenderFrame();

        ImGui::Render();
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clearColor);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        HRESULT hr = g_pSwapChain->Present(1, 0); // VSync увімкнено
        g_swapChainOccluded = (hr == DXGI_STATUS_OCCLUDED);
    }

    // Гарантоване прибирання: знімаємо рамку, знімаємо хуки та повертаємо всі заголовки вікон
    gui.ClearActiveHighlight();
    hookManager.Stop(true);

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    return 0;
}