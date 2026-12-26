#include "CrashHandler.h"

#include <QDir>
#include <QStandardPaths>

#include <string>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#endif

namespace CrashHandler {

#ifdef Q_OS_WIN

namespace {

std::wstring g_dumpDirectory;
std::wstring g_crashLogPath;
std::wstring g_logPath;
volatile LONG g_handling = 0;

typedef WINBOOL(WINAPI *MiniDumpWriteDumpFn)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                                             CONST PMINIDUMP_EXCEPTION_INFORMATION,
                                             CONST PMINIDUMP_USER_STREAM_INFORMATION,
                                             CONST PMINIDUMP_CALLBACK_INFORMATION);

void appendUtf8(const std::wstring &path, const char *utf8, int size)
{
	if (path.empty() || utf8 == nullptr || size <= 0)
		return;
	HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
	                          nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE)
		return;
	DWORD written = 0;
	WriteFile(file, utf8, static_cast<DWORD>(size), &written, nullptr);
	FlushFileBuffers(file);
	CloseHandle(file);
}

LONG WINAPI crashFilter(EXCEPTION_POINTERS *info)
{
	// Never re-enter: a fault while writing the dump (e.g. a corrupted heap)
	// must fall through to the default OS handling instead of recursing.
	if (InterlockedCompareExchange(&g_handling, 1, 0) != 0)
		return EXCEPTION_CONTINUE_SEARCH;

	const DWORD code = (info && info->ExceptionRecord) ? info->ExceptionRecord->ExceptionCode : 0;
	const void *address = (info && info->ExceptionRecord) ? info->ExceptionRecord->ExceptionAddress : nullptr;
	const DWORD threadId = GetCurrentThreadId();
	const DWORD pid = GetCurrentProcessId();

	SYSTEMTIME localTime;
	GetLocalTime(&localTime);
	wchar_t baseName[128];
	swprintf(baseName, 128, L"crash_%lu_%04u%02u%02u_%02u%02u%02u_%03u", pid,
	         localTime.wYear, localTime.wMonth, localTime.wDay, localTime.wHour, localTime.wMinute,
	         localTime.wSecond, localTime.wMilliseconds);
	const std::wstring dumpPath = g_dumpDirectory + L"\\" + baseName + L".dmp";

	bool dumpWritten = false;
	HANDLE dumpFile = CreateFileW(dumpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
	                              FILE_ATTRIBUTE_NORMAL, nullptr);
	if (dumpFile != INVALID_HANDLE_VALUE) {
		HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll");
		MiniDumpWriteDumpFn writeDump = dbghelp
			? reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump"))
			: nullptr;
		if (writeDump) {
			MINIDUMP_EXCEPTION_INFORMATION exceptionInfo;
			exceptionInfo.ThreadId = threadId;
			exceptionInfo.ExceptionPointers = info;
			exceptionInfo.ClientPointers = FALSE;
			const MINIDUMP_TYPE dumpType = static_cast<MINIDUMP_TYPE>(
				MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules
				| MiniDumpWithIndirectlyReferencedMemory);
			dumpWritten = writeDump(GetCurrentProcess(), pid, dumpFile, dumpType, &exceptionInfo,
			                        nullptr, nullptr) != FALSE;
		}
		if (dbghelp)
			FreeLibrary(dbghelp);
		FlushFileBuffers(dumpFile);
		CloseHandle(dumpFile);
		if (!dumpWritten)
			DeleteFileW(dumpPath.c_str());
	}

	wchar_t summary[1024];
	swprintf(summary, 1024,
	         L"crash: unhandled exception code=0x%08lX address=%p thread=%lu dump='%ls' (%ls)",
	         static_cast<unsigned long>(code), address, static_cast<unsigned long>(threadId),
	         dumpWritten ? dumpPath.c_str() : L"<none>",
	         dumpWritten ? L"written" : L"not written");
	summary[1023] = L'\0';

	// The crash summary is written with plain Win32 calls (no CRT heap or Qt
	// mutexes) to the configured log file, a dedicated crash.log next to the
	// dumps and stderr.
	char utf8[2048];
	const int utf8Len = WideCharToMultiByte(CP_UTF8, 0, summary, -1, utf8, sizeof(utf8) - 2,
	                                        nullptr, nullptr);
	if (utf8Len > 0) {
		utf8[utf8Len - 1] = '\n';
		appendUtf8(g_logPath, utf8, utf8Len);
		appendUtf8(g_crashLogPath, utf8, utf8Len);
		HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
		if (err != nullptr && err != INVALID_HANDLE_VALUE) {
			DWORD written = 0;
			WriteFile(err, utf8, static_cast<DWORD>(utf8Len), &written, nullptr);
		}
	}
	return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

void install(const QString &dumpDirectory, const QString &logPath)
{
	const QString dir = dumpDirectory.isEmpty() ? defaultDumpDirectory() : dumpDirectory;
	QDir().mkpath(dir);
	g_dumpDirectory = QDir::toNativeSeparators(dir).toStdWString();
	g_crashLogPath = g_dumpDirectory + L"\\crash.log";
	g_logPath = logPath.isEmpty() ? std::wstring() : logPath.toStdWString();
	SetUnhandledExceptionFilter(crashFilter);
}

#else

void install(const QString &, const QString &)
{
}

#endif

QString defaultDumpDirectory()
{
	QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
	if (base.isEmpty())
		base = QDir::homePath() + QStringLiteral("/.windaegis");
	return QDir(base).filePath(QStringLiteral("crash-dumps"));
}

} // namespace CrashHandler
