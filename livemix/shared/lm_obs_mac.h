/* SPDX-License-Identifier: MIT */
#ifndef LM_OBS_MAC_H
#define LM_OBS_MAC_H

#include "lm_obs_protocol.h"
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <wchar.h>

/* Darwin keeps a POSIX shm name until explicitly unlinked. Keep the v1 payload
 * on its own page so OBS can map it read-only. The preceding page tracks open
 * views, including across writer restarts. Only open/close touch this page.
 * 16 KiB is aligned on both Intel and Apple Silicon (including Rosetta). */
#define LM_OBS_MAC_PREFIX 16384u
typedef struct lm_obs_mac_control {
    int32_t gate;
    uint32_t bytes;
    int32_t holders[1 + 2 * LM_OBS_MAX_READERS]; /* zero reserved for the sole writer */
} lm_obs_mac_control;

typedef struct lm_obs_mac_mapping {
    char name[32];
    lm_obs_mac_control* control;
    size_t length;
    unsigned slot;
    void* data;
} lm_obs_mac_mapping;

enum lm_obs_mac_access { LM_OBS_READ, LM_OBS_WRITE, LM_OBS_PRESENCE };

/* shm_open names have a 31-byte limit. Hash the complete resolved Unicode
 * name, including any test override and the peer / metadata / reader suffix. */
static inline void lm_obs_mac_name(char* out, const wchar_t* name)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (; *name; ++name)
        hash = (hash ^ (uint32_t) *name) * UINT64_C(1099511628211);
    snprintf(out, 32, "/lm.%08x.%016llx", (unsigned) geteuid(), (unsigned long long) hash);
}

static inline bool lm_obs_mac_dead(int32_t pid)
{
    return pid > 0 && pid != getpid() && kill(pid, 0) < 0 && errno == ESRCH;
}

/* Serialise attaching a view against the last detach/unlink. A process that
 * has already opened a retired name must reopen it. No audio thread waits. */
static inline bool lm_obs_mac_enter(lm_obs_mac_control* c)
{
    int32_t owner = 0;
    while (!__atomic_compare_exchange_n(&c->gate, &owner, getpid(), false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        if (owner < 0) return false;
        if (!lm_obs_mac_dead(owner)) {
            sched_yield();
            owner = 0;
        }
    }
    return true;
}

static inline void lm_obs_mac_close(void* handle)
{
    lm_obs_mac_mapping* m = (lm_obs_mac_mapping*) handle;
    if (!m) return;
    lm_obs_mac_control* c = m->control;
    if (lm_obs_mac_enter(c)) {
        c->holders[m->slot] = 0;
        bool last = true;
        for (unsigned i = 0; i < sizeof(c->holders) / sizeof(c->holders[0]); ++i)
            if (c->holders[i] && !lm_obs_mac_dead(c->holders[i])) last = false;
        const bool retired = last && shm_unlink(m->name) == 0;
        __atomic_store_n(&c->gate, retired ? -1 : 0, __ATOMIC_RELEASE);
    }
    munmap(c, m->length);
    free(m);
}

static inline lm_obs_mac_mapping* lm_obs_mac_open(const wchar_t* name, size_t bytes, enum lm_obs_mac_access access)
{
    if (!name || !*name) { errno = EINVAL; return NULL; }
    lm_obs_mac_mapping* m = (lm_obs_mac_mapping*) calloc(1, sizeof(*m));
    if (!m) return NULL;
    lm_obs_mac_name(m->name, name);
    m->length = LM_OBS_MAC_PREFIX + bytes;
    for (;;) {
        int fd = shm_open(m->name, O_RDWR | (access == LM_OBS_READ ? 0 : O_CREAT), 0600);
        if (fd < 0) break;
        struct stat st;
        if (fstat(fd, &st) != 0 || st.st_uid != geteuid() || (st.st_mode & 077)) {
            close(fd);
            errno = EACCES;
            break;
        }
        /* Darwin allows sizing a shm object just once. Another opener may
         * have sized it between fstat and ftruncate. Never truncate live PCM. */
        if (!st.st_size && access != LM_OBS_READ) {
            if (ftruncate(fd, (off_t) m->length) == 0) st.st_size = (off_t) m->length;
            else if (fstat(fd, &st) != 0) st.st_size = 0;
        }
        if (st.st_size < (off_t) m->length) {
            close(fd);
            errno = EINVAL;
            break;
        }
        void* base = mmap(NULL, m->length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (base == MAP_FAILED) break;
        lm_obs_mac_control* c = (lm_obs_mac_control*) base;
        if (!lm_obs_mac_enter(c)) {
            munmap(base, m->length);
            continue;
        }
        if (!c->bytes && access != LM_OBS_READ) c->bytes = (uint32_t) bytes;
        unsigned slot = access == LM_OBS_WRITE ? 0 : 1;
        const unsigned limit = access == LM_OBS_WRITE ? 1 : sizeof(c->holders) / sizeof(c->holders[0]);
        while (slot < limit && c->holders[slot] && !lm_obs_mac_dead(c->holders[slot])) ++slot;
        if (c->bytes != bytes || slot == limit) {
            __atomic_store_n(&c->gate, 0, __ATOMIC_RELEASE);
            munmap(base, m->length);
            errno = slot == limit ? EBUSY : EINVAL;
            break;
        }
        c->holders[slot] = getpid();
        m->slot = slot;
        m->control = c;
        m->data = (char*) base + LM_OBS_MAC_PREFIX;
        if (access == LM_OBS_PRESENCE) {
            lm_obs_readers* r = (lm_obs_readers*) m->data;
            if (!r->magic) {
                r->protocol_major = LM_OBS_PROTOCOL_MAJOR;
                r->slot_count = LM_OBS_MAX_READERS;
                r->magic = LM_OBS_MAGIC;
            }
        }
        __atomic_store_n(&c->gate, 0, __ATOMIC_RELEASE);
        if (access == LM_OBS_READ && mprotect(m->data, bytes, PROT_READ) != 0) {
            lm_obs_mac_close(m);
            return NULL;
        }
        return m;
    }
    free(m);
    return NULL;
}
#endif
