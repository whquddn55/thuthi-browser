// thuthi_browser_update.exe: puts the next version in the place of the browser,
// which cannot do it itself while it runs. See updater.cpp.
//   <process id> <folder of the browser> <folder of the next version>
//   <file to delete afterwards> <program to start, or -> [arguments ...]
// A program of its own without any DLL, so that it holds nothing in the folders.

#include <windows.h>
#include <shellapi.h>

#include <string>

namespace {

// Something may still read in there: what is left of the browser, or a scan for
// viruses.
bool Move(const std::wstring& from, const std::wstring& to, int seconds) {
  for (int i = 0; i < seconds * 10; ++i) {
    if (MoveFileExW(from.c_str(), to.c_str(), 0)) return true;
    Sleep(100);
  }
  return false;
}

std::wstring Quoted(const std::wstring& argument) {
  std::wstring text = L"\"";
  size_t slashes = 0;
  for (const wchar_t c : argument) {
    if (c == L'\\') {
      ++slashes;
      continue;
    }
    text.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
    slashes = 0;
    text += c;
  }
  text.append(slashes * 2, L'\\');
  return text + L"\"";
}

}  // namespace

int APIENTRY wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  int count = 0;
  LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count);
  if (!arguments || count < 6) return 2;
  const std::wstring app = arguments[2];
  const std::wstring next = arguments[3];
  const std::wstring old = next + L".old";
  const std::wstring program = arguments[5];

  if (HANDLE browser = OpenProcess(SYNCHRONIZE, FALSE,
                                   wcstoul(arguments[1], nullptr, 10))) {
    WaitForSingleObject(browser, 60 * 1000);
    CloseHandle(browser);
  }

  bool changed = false;
  if (GetFileAttributesW(arguments[4]) != INVALID_FILE_ATTRIBUTES &&
      Move(app, old, 30)) {
    changed = Move(next, app, 30);
    if (changed) {
      DeleteFileW(arguments[4]);
      Move(old, next, 5);  // where the new version clears it away
    } else {
      Move(old, app, 60);
    }
  }

  if (program != L"-") {
    std::wstring command = Quoted(app + L"\\" + program);
    for (int i = 6; i < count; ++i) command += L" " + Quoted(arguments[i]);
    STARTUPINFOW start = {};
    start.cb = sizeof(start);
    PROCESS_INFORMATION process = {};
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0,
                       nullptr, app.c_str(), &start, &process)) {
      CloseHandle(process.hThread);
      CloseHandle(process.hProcess);
    }
  }
  return changed ? 0 : 1;
}
