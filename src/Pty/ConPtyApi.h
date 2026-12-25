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

#ifndef CONPTYAPI_H
#define CONPTYAPI_H

#ifdef _WIN32

#include <windows.h>

// Newer Windows SDKs and MinGW-w64 releases (7.0+) declare the pseudo console
// API together with PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE. The MinGW-w64
// toolchain shipped with Qt 5.15 (GCC 8.1) predates it, so on those toolchains
// the API is resolved from kernel32.dll at runtime instead. The presence of the
// macro is the only reliable feature probe: HPCON itself is a typedef and
// cannot be tested with #ifdef.
#ifndef PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE
#define WT_CONPTY_API_DYNAMIC 1
typedef HANDLE HPCON;
#define PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE ProcThreadAttributeValue(22, FALSE, TRUE, FALSE)
#endif

namespace ConPtyApi {

// Resolves (once) and reports whether the pseudo console API is available.
// Returns false on Windows versions older than 10.0.17763.
bool resolve();

HRESULT createPseudoConsole(COORD size, HANDLE input, HANDLE output, DWORD flags, HPCON *phPC);
HRESULT resizePseudoConsole(HPCON hPC, COORD size);
void closePseudoConsole(HPCON hPC);

} // namespace ConPtyApi

#endif // _WIN32

#endif // CONPTYAPI_H
