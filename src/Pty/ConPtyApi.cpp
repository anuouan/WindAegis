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

#include "ConPtyApi.h"

#ifdef _WIN32

namespace {

#ifdef WT_CONPTY_API_DYNAMIC

typedef HRESULT(WINAPI *CreatePseudoConsoleFn)(COORD, HANDLE, HANDLE, DWORD, HPCON *);
typedef HRESULT(WINAPI *ResizePseudoConsoleFn)(HPCON, COORD);
typedef void(WINAPI *ClosePseudoConsoleFn)(HPCON);

struct DynamicConPtyApi {
	CreatePseudoConsoleFn create = nullptr;
	ResizePseudoConsoleFn resize = nullptr;
	ClosePseudoConsoleFn close = nullptr;
	bool resolved = false;
	bool loaded = false;

	void load() {
		if (loaded) {
			return;
		}
		loaded = true;

		HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
		if (!kernel) {
			kernel = LoadLibraryW(L"kernel32.dll");
		}
		if (!kernel) {
			return;
		}

		create = reinterpret_cast<CreatePseudoConsoleFn>(reinterpret_cast<void *>(GetProcAddress(kernel, "CreatePseudoConsole")));
		resize = reinterpret_cast<ResizePseudoConsoleFn>(reinterpret_cast<void *>(GetProcAddress(kernel, "ResizePseudoConsole")));
		close = reinterpret_cast<ClosePseudoConsoleFn>(reinterpret_cast<void *>(GetProcAddress(kernel, "ClosePseudoConsole")));
		resolved = (create != nullptr && resize != nullptr && close != nullptr);
	}
};

DynamicConPtyApi &api() {
	static DynamicConPtyApi instance;
	instance.load();
	return instance;
}

#endif // WT_CONPTY_API_DYNAMIC

} // namespace

namespace ConPtyApi {

bool resolve() {
#ifdef WT_CONPTY_API_DYNAMIC
	return api().resolved;
#else
	return true;
#endif
}

HRESULT createPseudoConsole(COORD size, HANDLE input, HANDLE output, DWORD flags, HPCON *phPC) {
#ifdef WT_CONPTY_API_DYNAMIC
	DynamicConPtyApi &a = api();
	if (!a.create) {
		return E_NOTIMPL;
	}
	return a.create(size, input, output, flags, phPC);
#else
	return CreatePseudoConsole(size, input, output, flags, phPC);
#endif
}

HRESULT resizePseudoConsole(HPCON hPC, COORD size) {
#ifdef WT_CONPTY_API_DYNAMIC
	DynamicConPtyApi &a = api();
	if (!a.resize) {
		return E_NOTIMPL;
	}
	return a.resize(hPC, size);
#else
	return ResizePseudoConsole(hPC, size);
#endif
}

void closePseudoConsole(HPCON hPC) {
#ifdef WT_CONPTY_API_DYNAMIC
	DynamicConPtyApi &a = api();
	if (a.close) {
		a.close(hPC);
	}
#else
	ClosePseudoConsole(hPC);
#endif
}

} // namespace ConPtyApi

#endif // _WIN32
