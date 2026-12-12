#include "FFmpegProcess.hpp"
#include <Geode/Geode.hpp>

#ifdef GEODE_IS_WINDOWS
#include <Windows.h>

using namespace geode::prelude;

namespace {
    std::wstring quote(std::string const& s) {
        auto w = geode::utils::string::utf8ToWide(s);
        std::wstring out = L"\"";
        for (auto c : w) { if (c == L'"') out += L'\\'; out += c; }
        return out + L"\"";
    }
    std::wstring cmdline(std::filesystem::path const& exe, std::vector<std::string> const& args) {
        std::wstring c = L"\"" + exe.wstring() + L"\"";
        for (auto& a : args) c += L" " + quote(a);
        return c;
    }
}

namespace rec {

bool FFmpegProcess::start(std::filesystem::path const& exe, std::vector<std::string> const& args) {
    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 4 * 1024 * 1024)) return false;
    SetHandleInformation(wr, HANDLE_FLAG_INHERIT, 0); // child must not inherit our write end

    STARTUPINFOW si{}; si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = rd;
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE); // TODO: redirect to a log file
    PROCESS_INFORMATION pi{};
    auto cl = cmdline(exe, args);
    BOOL ok = CreateProcessW(nullptr, cl.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(rd);
    if (!ok) { CloseHandle(wr); return false; }
    m_process = pi.hProcess; m_thread = pi.hThread; m_stdinWr = wr;
    return true;
}

bool FFmpegProcess::write(uint8_t const* data, size_t size) {
    while (size) {
        DWORD n = 0;
        if (!WriteFile((HANDLE)m_stdinWr, data, (DWORD)std::min<size_t>(size, 1u << 24), &n, nullptr)) return false;
        data += n; size -= n;
    }
    return true;
}

void FFmpegProcess::closeInput() {
    if (m_stdinWr) { CloseHandle((HANDLE)m_stdinWr); m_stdinWr = nullptr; }
}

std::string FFmpegProcess::createAudioPipe() {
    static std::atomic<unsigned> counter = 0;
    auto name = L"\\\\.\\pipe\\veloce-audio-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(counter++);
    HANDLE h = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_OUTBOUND, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 1 << 20, 0, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    m_audioPipe = h;
    m_audioName = name;
    m_audioConnected = false;
    return geode::utils::string::wideToUtf8(name);
}

bool FFmpegProcess::connectAudio() {
    if (!m_audioPipe) return false;
    bool ok = ConnectNamedPipe((HANDLE)m_audioPipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED;
    m_audioConnected = ok;
    return ok;
}

bool FFmpegProcess::writeAudio(uint8_t const* data, size_t size) {
    while (size) {
        DWORD n = 0;
        if (!WriteFile((HANDLE)m_audioPipe, data, (DWORD)std::min<size_t>(size, 1u << 20), &n, nullptr)) return false;
        data += n; size -= n;
    }
    return true;
}

void FFmpegProcess::unblockAudio() {
    if (!m_audioPipe || m_audioConnected) return;
    HANDLE c = CreateFileW(m_audioName.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (c != INVALID_HANDLE_VALUE) CloseHandle(c);
}

void FFmpegProcess::finishAudio(bool flush) {
    if (!m_audioPipe) return;
    if (flush && m_audioConnected) FlushFileBuffers((HANDLE)m_audioPipe);
    CloseHandle((HANDLE)m_audioPipe);
    m_audioPipe = nullptr;
}

void FFmpegProcess::close() {
    finishAudio(false);
    closeInput();
    if (m_process) {
        WaitForSingleObject((HANDLE)m_process, 15000); // let ffmpeg finalize the file
        CloseHandle((HANDLE)m_process); m_process = nullptr;
    }
    if (m_thread) { CloseHandle((HANDLE)m_thread); m_thread = nullptr; }
}

bool FFmpegProcess::running() const {
    return m_process && WaitForSingleObject((HANDLE)m_process, 0) == WAIT_TIMEOUT;
}

int runCapture(std::filesystem::path const& exe, std::vector<std::string> const& args, std::string& out) {
    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{}; si.cb = sizeof(si); si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr; si.hStdError = wr;
    PROCESS_INFORMATION pi{};
    auto cl = cmdline(exe, args);
    if (!CreateProcessW(nullptr, cl.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(rd); CloseHandle(wr); return -1;
    }
    CloseHandle(wr);
    char buf[4096]; DWORD n;
    while (ReadFile(rd, buf, sizeof(buf), &n, nullptr) && n) out.append(buf, n);
    WaitForSingleObject(pi.hProcess, 30000);
    DWORD code = 0; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(rd); CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return (int)code;
}

}
#endif
