/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LIVEMIX_TEST_PLATFORM_H
#define LIVEMIX_TEST_PLATFORM_H

#include "lm_obs_protocol.h"
#include "worker.h"
#include <stdlib.h>
#include <wchar.h>
#ifdef __APPLE__
#include "lm_obs_mac.h"
#endif

enum test_access { TEST_CREATE, TEST_REOPEN, TEST_READ, TEST_READ_WRITE };
static inline void *test_map(void **handle, const wchar_t *name, uint32_t bytes, enum test_access mode)
{
#ifdef __APPLE__
	enum lm_obs_mac_access access = mode == TEST_READ ? LM_OBS_READ :
		mode == TEST_READ_WRITE ? LM_OBS_PRESENCE : LM_OBS_WRITE;
	lm_obs_mac_mapping *m = lm_obs_mac_open(name, bytes, access);
	*handle = m;
	return m ? m->data : NULL;
#else
	DWORD access = mode == TEST_READ ? FILE_MAP_READ : FILE_MAP_ALL_ACCESS;
	*handle = mode == TEST_CREATE ? CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, bytes, name)
				     : OpenFileMappingW(access, FALSE, name);
	return *handle ? MapViewOfFile(*handle, access, 0, 0, bytes) : NULL;
#endif
}

static inline void test_close(void *handle, void *data)
{
#ifdef __APPLE__
	(void)data;
	lm_obs_mac_close(handle);
#else
	if (data) UnmapViewOfFile(data);
	if (handle) CloseHandle(handle);
#endif
}

static inline bool test_setenv(const wchar_t *key, const wchar_t *value)
{
#ifdef __APPLE__
	char variable[64], text[512];
	if (wcstombs(variable, key, sizeof(variable)) >= sizeof(variable)) return false;
	if (!value) return unsetenv(variable) == 0;
	return wcstombs(text, value, sizeof(text)) < sizeof(text) && setenv(variable, text, 1) == 0;
#else
	return SetEnvironmentVariableW(key, value) != 0;
#endif
}

static inline uintptr_t test_thread_id(void)
{
#ifdef __APPLE__
	return (uintptr_t)pthread_self();
#else
	return GetCurrentThreadId();
#endif
}

static inline void test_wait_ms(void)
{
#ifdef __APPLE__
	usleep(1000);
#else
	Sleep(1);
#endif
}
#endif
