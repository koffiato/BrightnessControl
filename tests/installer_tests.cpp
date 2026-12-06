#include "core/raii.hpp"
#include "installer/installer_engine.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

int g_failed = 0;

void ExpectImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "  [FAIL] line " << line << ": " << expr << '\n';
        ++g_failed;
    }
}

#define EXPECT_TRUE(expr) ExpectImpl(static_cast<bool>(expr), #expr, __LINE__)
#define EXPECT_EQ(a, b) ExpectImpl((a) == (b), #a " == " #b, __LINE__)

void TestParseInstallerArgs() {
    using namespace brightness::installer;

    {
        const std::array<std::wstring_view, 0> empty{};
        const auto parsed = ParseInstallerArgs(empty, L"BrightnessControlSetup.exe");
        EXPECT_TRUE(!parsed.uninstallMode);
        EXPECT_TRUE(!parsed.silent);
        EXPECT_TRUE(parsed.createStartMenuShortcut);
        EXPECT_TRUE(!parsed.createDesktopShortcut);
        EXPECT_TRUE(parsed.enableAutostart);
        EXPECT_TRUE(parsed.launchAfterInstall);
        EXPECT_TRUE(parsed.registerWithWindows);
        EXPECT_TRUE(!parsed.customInstallDir.has_value());
    }

    {
        const std::array<std::wstring_view, 0> empty{};
        EXPECT_TRUE(ParseInstallerArgs(empty, L"Uninstall.exe").uninstallMode);
        EXPECT_TRUE(ParseInstallerArgs(empty, L"uninstall.exe").uninstallMode);
    }

    {
        const std::array<std::wstring_view, 8> flags = {
            L"--silent",
            L"--uninstall",
            L"--dir",
            L"C:\\Temp\\MyDir",
            L"--no-autostart",
            L"--no-shortcuts",
            L"--no-launch",
            L"--no-register",
        };
        const auto parsed = ParseInstallerArgs(flags, L"Setup.exe");
        EXPECT_TRUE(parsed.silent);
        EXPECT_TRUE(parsed.uninstallMode);
        EXPECT_TRUE(parsed.customInstallDir.has_value());
        EXPECT_EQ(*parsed.customInstallDir, std::filesystem::path(L"C:\\Temp\\MyDir"));
        EXPECT_TRUE(!parsed.enableAutostart);
        EXPECT_TRUE(!parsed.createStartMenuShortcut);
        EXPECT_TRUE(!parsed.createDesktopShortcut);
        EXPECT_TRUE(!parsed.launchAfterInstall);
        EXPECT_TRUE(!parsed.registerWithWindows);
    }

    {
        const std::array<std::wstring_view, 2> flags = {L"/S", L"--desktop-shortcut"};
        const auto parsed = ParseInstallerArgs(flags, L"BrightnessControlSetup.exe");
        EXPECT_TRUE(parsed.silent);
        EXPECT_TRUE(parsed.createDesktopShortcut);
        EXPECT_TRUE(parsed.createStartMenuShortcut);
    }
}

void TestWritePayloadAndShortcut() {
    using namespace brightness::installer;

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path tempDir =
        std::filesystem::temp_directory_path() / (L"bc_installer_unit_" + std::to_wstring(stamp));
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);

    const std::filesystem::path targetExe = tempDir / L"nested" / L"TestApp.exe";
    const std::vector<std::byte> payloadV1 = {
        std::byte{0x4D}, std::byte{0x5A}, std::byte{0x90}, std::byte{0x00}, std::byte{0x01}};
    const std::vector<std::byte> payloadV2 = {
        std::byte{0x4D}, std::byte{0x5A}, std::byte{0x02}, std::byte{0x03}};

    auto w1 = WritePayloadToFile(payloadV1, targetExe);
    EXPECT_TRUE(w1.has_value());
    EXPECT_TRUE(std::filesystem::exists(targetExe));
    EXPECT_EQ(std::filesystem::file_size(targetExe), payloadV1.size());

    // Verify atomic overwrite
    auto w2 = WritePayloadToFile(payloadV2, targetExe);
    EXPECT_TRUE(w2.has_value());
    EXPECT_EQ(std::filesystem::file_size(targetExe), payloadV2.size());

    {
        std::ifstream ifs(targetExe, std::ios::binary);
        std::vector<std::byte> readBack(payloadV2.size());
        ifs.read(reinterpret_cast<char*>(readBack.data()), static_cast<std::streamsize>(readBack.size()));
        EXPECT_TRUE(std::ranges::equal(readBack, payloadV2));
    }

    brightness::ComScope com;
    EXPECT_TRUE(com.Succeeded());
    const std::filesystem::path lnkPath = tempDir / L"BrightnessControl.lnk";
    auto scRes = CreateShortcut(lnkPath, targetExe, L"BrightnessControl Test Shortcut");
    EXPECT_TRUE(scRes.has_value());
    EXPECT_TRUE(std::filesystem::exists(lnkPath));
    EXPECT_TRUE(std::filesystem::file_size(lnkPath) > 0);

    std::filesystem::remove_all(tempDir, ec);
}

void TestFormatUninstallCommandAndResolveDir() {
    using namespace brightness::installer;

    const std::filesystem::path exe(L"C:\\Temp\\App & Tools\\Uninstall.exe");
    const std::filesystem::path dirWithSlash(L"C:\\Temp\\App & Tools\\");

    EXPECT_EQ(
        FormatUninstallCommand(exe, dirWithSlash, false),
        std::wstring{L"\"C:\\Temp\\App & Tools\\Uninstall.exe\" --uninstall --dir \"C:\\Temp\\App & Tools\""});
    EXPECT_EQ(
        FormatUninstallCommand(exe, dirWithSlash, true),
        std::wstring{L"\"C:\\Temp\\App & Tools\\Uninstall.exe\" --uninstall --silent --dir \"C:\\Temp\\App & Tools\""});

    const std::filesystem::path rootDir(L"D:\\");
    EXPECT_EQ(
        FormatUninstallCommand(std::filesystem::path(L"D:\\Uninstall.exe"), rootDir, false),
        std::wstring{L"\"D:\\Uninstall.exe\" --uninstall --dir \"D:\\\""});

    InstallerArgs defaultArgs;
    EXPECT_EQ(ResolveInstallDir(defaultArgs), DefaultInstallDir());

    InstallerArgs customArgs;
    customArgs.customInstallDir = std::filesystem::path(L"C:\\Custom\\Brightness");
    EXPECT_EQ(ResolveInstallDir(customArgs), std::filesystem::path(L"C:\\Custom\\Brightness"));
}

} // namespace

int main() {
    std::cout << "Running BrightnessControl installer tests...\n";
    TestParseInstallerArgs();
    TestWritePayloadAndShortcut();
    TestFormatUninstallCommandAndResolveDir();

    if (g_failed != 0) {
        std::cerr << g_failed << " assertion(s) failed.\n";
        return 1;
    }

    std::cout << "All BrightnessControl installer tests passed.\n";
    return 0;
}
