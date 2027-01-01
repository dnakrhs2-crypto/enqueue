/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LIVEMIX_WORKER_H
#define LIVEMIX_WORKER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __APPLE__
#include <pthread.h>
#include <unistd.h>
typedef pthread_t lm_thread;
typedef pthread_mutex_t lm_mutex;
typedef volatile int32_t lm_flag;
#define LM_THREAD_RESULT void *
static inline lm_thread lm_start_thread(void *(*fn)(void *), void *arg)
{
	pthread_t thread;
	return pthread_create(&thread, NULL, fn, arg) == 0 ? thread : NULL;
}
static inline void lm_join_thread(lm_thread thread) { pthread_join(thread, NULL); }
static inline void lm_lock(lm_mutex *mutex) { pthread_mutex_lock(mutex); }
static inline void lm_unlock(lm_mutex *mutex) { pthread_mutex_unlock(mutex); }
static inline int32_t lm_flag_get(lm_flag *flag) { return __atomic_load_n(flag, __ATOMIC_ACQUIRE); }
static inline int32_t lm_flag_exchange(lm_flag *flag, int32_t next)
{
	return __atomic_exchange_n(flag, next, __ATOMIC_ACQ_REL);
}
#else
#include <windows.h>
typedef HANDLE lm_thread;
typedef SRWLOCK lm_mutex;
typedef volatile LONG lm_flag;
#define LM_THREAD_RESULT DWORD WINAPI
static inline lm_thread lm_start_thread(LPTHREAD_START_ROUTINE fn, void *arg)
{
	return CreateThread(NULL, 0, fn, arg, 0, NULL);
}
static inline void lm_join_thread(lm_thread thread)
{
	WaitForSingleObject(thread, INFINITE);
	CloseHandle(thread);
}
static inline void lm_lock(lm_mutex *mutex) { AcquireSRWLockExclusive(mutex); }
static inline void lm_unlock(lm_mutex *mutex) { ReleaseSRWLockExclusive(mutex); }
static inline LONG lm_flag_get(lm_flag *flag) { return InterlockedCompareExchange(flag, 0, 0); }
static inline LONG lm_flag_exchange(lm_flag *flag, LONG next) { return InterlockedExchange(flag, next); }
#endif
#endif
