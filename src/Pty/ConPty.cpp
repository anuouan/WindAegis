/*
 * Copyright 2020, WindTerm.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "ConPty.h"

#include <QThread>
#include <QSysInfo>

#include <atomic>
#include <cstring>
#include <string>

#ifdef Q_OS_WIN
#include <process.h>
#endif

#define CONPTY_MINIMAL_WINDOWS_VERSION 18309

class PipeThread : public QThread {
public:
	PipeThread(ConPty *conpty, LPVOID pipe)
		: QThread(conpty)
		, m_conpty(conpty)
		, m_pipe(pipe)
	{}

	DWORD nativeThreadId() const {
		return m_nativeThreadId.load(std::memory_order_relaxed);
	}

	void run() final {
		m_nativeThreadId.store(GetCurrentThreadId(), std::memory_order_relaxed);

		constexpr DWORD BUFF_SIZE = 512;
		char szBuffer[BUFF_SIZE];

		while (isInterruptionRequested() == false) {
			DWORD bytesRead = 0;
			bool readSuccess = ReadFile(m_pipe, szBuffer, BUFF_SIZE, &bytesRead, NULL);

			if (readSuccess == false) {
				if (isInterruptionRequested() == false) {
					m_conpty->setErrorCode(GetLastError());
				}
				return;
			}

			if (isInterruptionRequested()) {
				return;
			}

			if (bytesRead > 0) {
				m_conpty->appendBuffer(QByteArray(szBuffer, static_cast<int>(bytesRead)));
			}
		}
	}

private:
	ConPty *m_conpty;
	LPVOID m_pipe;
	std::atomic<DWORD> m_nativeThreadId{0};
};

ConPty::ConPty(QObject *parent /*= nullptr*/)
	: m_pipeThread(nullptr)
	, m_inPipe(INVALID_HANDLE_VALUE)
	, m_outPipe(INVALID_HANDLE_VALUE)
	, m_ptyHandler(reinterpret_cast<HPCON>(INVALID_HANDLE_VALUE))
{
	Q_UNUSED(parent)
}

ConPty::~ConPty() {
	stop();
}

void ConPty::appendBuffer(const QByteArray &buffer) {
	if (buffer.isEmpty() == false) {
		{
			ThreadLocker<SpinMutex> locker(m_mutex);
			m_buffer.append(buffer);
		}
		emit readyRead();
	}
}

HRESULT ConPty::createPseudoConsoleAndPipes(HPCON *phPC, HANDLE *phPipeIn, HANDLE *phPipeOut,
											qint16 rows, qint16 columns) {
	HRESULT hr = E_UNEXPECTED;
	HANDLE hPipePTYIn = INVALID_HANDLE_VALUE;
	HANDLE hPipePTYOut = INVALID_HANDLE_VALUE;

	if (phPC == nullptr || phPipeIn == nullptr || phPipeOut == nullptr) {
		return E_INVALIDARG;
	}

	*phPC = reinterpret_cast<HPCON>(INVALID_HANDLE_VALUE);
	*phPipeIn = INVALID_HANDLE_VALUE;
	*phPipeOut = INVALID_HANDLE_VALUE;

	// The pipe ends handed to CreatePseudoConsole must be created first,
	// otherwise both sides of each pipe would be owned by this process.
	if (CreatePipe(&hPipePTYIn, phPipeOut, NULL, 0)
		&& CreatePipe(phPipeIn, &hPipePTYOut, NULL, 0)) {
#if COMPILE_CONPTY_ENABLED
		hr = ConPtyApi::createPseudoConsole({columns, rows}, hPipePTYIn, hPipePTYOut, 0, phPC);
#else
		hr = E_NOTIMPL;
#endif
	} else {
		hr = HRESULT_FROM_WIN32(GetLastError());
	}

	if (INVALID_HANDLE_VALUE != hPipePTYOut) {
		CloseHandle(hPipePTYOut);
	}
	if (INVALID_HANDLE_VALUE != hPipePTYIn) {
		CloseHandle(hPipePTYIn);
	}

	if (hr != S_OK) {
		if (*phPipeIn != INVALID_HANDLE_VALUE) {
			CloseHandle(*phPipeIn);
			*phPipeIn = INVALID_HANDLE_VALUE;
		}
		if (*phPipeOut != INVALID_HANDLE_VALUE) {
			CloseHandle(*phPipeOut);
			*phPipeOut = INVALID_HANDLE_VALUE;
		}
	}

	return hr;
}

HRESULT ConPty::initStartupInfoAttachedToPseudoConsole(STARTUPINFOEX *pStartupInfo, HPCON hPC) {
	HRESULT hr = E_UNEXPECTED;

	if (pStartupInfo) {
		SIZE_T attrListSize = 0;

		pStartupInfo->StartupInfo.cb = sizeof(STARTUPINFOEX);

		// Tell CreateProcess not to inherit the parent's standard handles.
		// With STARTF_USESTDHANDLES and NULL handles, the pseudo console
		// assigns its own console handles to the child. Without this, the
		// child inherits the parent's handles (or NULL when the parent has
		// none), so console programs such as cmd.exe see a non-console
		// stdin (immediate EOF) and exit right away.
		pStartupInfo->StartupInfo.dwFlags = STARTF_USESTDHANDLES;
		pStartupInfo->StartupInfo.hStdInput = NULL;
		pStartupInfo->StartupInfo.hStdOutput = NULL;
		pStartupInfo->StartupInfo.hStdError = NULL;

		InitializeProcThreadAttributeList(NULL, 1, 0, &attrListSize);

		pStartupInfo->lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(malloc(attrListSize));

		if (pStartupInfo->lpAttributeList
			&& InitializeProcThreadAttributeList(pStartupInfo->lpAttributeList, 1, 0, &attrListSize)) {
			hr = UpdateProcThreadAttribute(
				pStartupInfo->lpAttributeList,
				0,
				PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
				hPC,
				sizeof(HPCON),
				NULL,
				NULL
			) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
		} else {
			hr = HRESULT_FROM_WIN32(GetLastError());
		}
	}
	return hr;
}

bool ConPty::createProcess(QString command, const QString &arguments,
						   const QString &workingDirectory, const QStringList &environment,
						   qint16 rows, qint16 columns) {
	if (isAvailable() == false) {
		setErrorString(tr("Windows 10 version below 1809 is not supported."));
		return false;
	}
	stop();

	HRESULT hr = createPseudoConsoleAndPipes(&m_ptyHandler, &m_inPipe, &m_outPipe, rows, columns);

	if (hr == S_OK) {
		m_startupInfo = std::make_unique<STARTUPINFOEX>();
		m_processInformation = std::make_unique<PROCESS_INFORMATION>();

		hr = initStartupInfoAttachedToPseudoConsole(m_startupInfo.get(), m_ptyHandler);

		if (hr == S_OK) {
			m_pipeThread = new PipeThread(this, m_inPipe);
			m_pipeThread->start();

			std::wstring env;
			if (environment.isEmpty() == false) {
				// CreateProcessW expects a block of NUL separated strings
				// terminated by an additional NUL.
				env = environment.join(QChar('\0')).toStdWString();
				env.append(1, L'\0');
				env.append(1, L'\0');
			}

			if (arguments.isEmpty() == false) {
				command.append(' ').append(arguments);
			}

			const int commandLength = command.size();
			LPWSTR szCommand = new wchar_t[commandLength + 1];
			if (command.toWCharArray(szCommand) != commandLength) {
				delete[] szCommand;
				hr = E_UNEXPECTED;
			} else {
				szCommand[commandLength] = L'\0';

				const std::wstring workingDirectoryString = workingDirectory.toStdWString();
				const DWORD creationFlags = EXTENDED_STARTUPINFO_PRESENT
					| (environment.isEmpty() ? 0 : CREATE_UNICODE_ENVIRONMENT);

				BOOL created = CreateProcess(
					NULL,
					szCommand,
					NULL,
					NULL,
					FALSE,
					creationFlags,
					environment.empty() ? NULL : const_cast<LPWSTR>(env.data()),
					workingDirectoryString.empty() ? NULL : workingDirectoryString.c_str(),
					&m_startupInfo->StartupInfo,
					m_processInformation.get()
				);

				if (created == FALSE) {
					hr = HRESULT_FROM_WIN32(GetLastError());
				}

				delete[] szCommand;
			}
		}
	}

	if (hr == S_OK) {
		m_rows = rows;
		m_columns = columns;

		installWinProcessEventNotifier(m_processInformation->hProcess);
		return true;
	}

	setErrorCode(static_cast<int>(hr));
	stop();
	return false;
}

bool ConPty::isAvailable() {
	bool ok = false;
	qint32 buildNumber = QSysInfo::kernelVersion().split('.').last().toInt(&ok);
	return ok && (buildNumber >= CONPTY_MINIMAL_WINDOWS_VERSION) && ConPtyApi::resolve();
}

QByteArray ConPty::readAll() {
	ThreadLocker<SpinMutex> locker(m_mutex);
	QByteArray buffer;
	buffer.swap(m_buffer);
	return buffer;
}

bool ConPty::resizeWindow(qint16 rows, qint16 columns) {
	if (rows <= 0 || columns <= 0) {
		return false;
	}

	if (rows == m_rows && columns == m_columns) {
		return true;
	}

	if (m_ptyHandler == INVALID_HANDLE_VALUE) {
		return false;
	}

#if COMPILE_CONPTY_ENABLED
	HRESULT hr = ConPtyApi::resizePseudoConsole(m_ptyHandler, {columns, rows});
	if (hr != S_OK) {
		return false;
	}
#endif

	m_rows = rows;
	m_columns = columns;
	return true;
}

void ConPty::stop() {
	if (m_pipeThread && m_pipeThread->isRunning()) {
		m_pipeThread->requestInterruption();
#ifdef Q_OS_WIN
		// A synchronous ReadFile() on the pipe does not return just because
		// the handle is closed, so cancel it explicitly.  Note that
		// QThread::currentThreadId() is static and would return the id of the
		// calling (GUI) thread, hence the id recorded by PipeThread itself.
		const DWORD threadId = m_pipeThread->nativeThreadId();
		if (threadId != 0) {
			HANDLE threadHandle = OpenThread(THREAD_TERMINATE, FALSE, threadId);
			if (threadHandle) {
				CancelSynchronousIo(threadHandle);
				CloseHandle(threadHandle);
			}
		}
#endif
	}

	if (m_ptyHandler != INVALID_HANDLE_VALUE) {
#if COMPILE_CONPTY_ENABLED
		ConPtyApi::closePseudoConsole(m_ptyHandler);
#endif
		m_ptyHandler = reinterpret_cast<HPCON>(INVALID_HANDLE_VALUE);
	}

	if (m_processInformation) {
		uninstallWinProcessEventNotifier(m_processInformation->hProcess);
		if (m_processInformation->hThread) {
			CloseHandle(m_processInformation->hThread);
		}
		if (m_processInformation->hProcess) {
			CloseHandle(m_processInformation->hProcess);
		}
		m_processInformation.reset();
	}

	if (m_startupInfo) {
		if (m_startupInfo->lpAttributeList) {
			DeleteProcThreadAttributeList(m_startupInfo->lpAttributeList);
			free(m_startupInfo->lpAttributeList);
		}
		m_startupInfo.reset();
	}

	if (m_inPipe != INVALID_HANDLE_VALUE) {
		CloseHandle(m_inPipe);
		m_inPipe = INVALID_HANDLE_VALUE;
	}

	if (m_outPipe != INVALID_HANDLE_VALUE) {
		CloseHandle(m_outPipe);
		m_outPipe = INVALID_HANDLE_VALUE;
	}

	if (m_pipeThread) {
		if (m_pipeThread->isRunning() && m_pipeThread->wait(3000) == false) {
			m_pipeThread->terminate();
			m_pipeThread->wait();
		}
		delete m_pipeThread;
		m_pipeThread = nullptr;
	}

	m_rows = -1;
	m_columns = -1;
}

qint64 ConPty::write(const QByteArray &text) {
	if (m_outPipe == INVALID_HANDLE_VALUE) {
		return -1;
	}

	DWORD bytesWritten = 0;
	if (WriteFile(m_outPipe, text.constData(), static_cast<DWORD>(text.size()), &bytesWritten, NULL) == FALSE) {
		return -1;
	}
	return bytesWritten;
}
