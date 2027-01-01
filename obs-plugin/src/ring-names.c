/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ring-names.h"
#include "lm_obs_protocol.h"
#include "lm_obs_metadata.h"

#include <stdbool.h>
#include <wchar.h>
#ifdef __APPLE__
#include <stdlib.h>
#include <xlocale.h>
#endif

static bool environment_name(const wchar_t *key, wchar_t name[128])
{
#ifdef __APPLE__
	char variable[64];
	if (wcstombs(variable, key, sizeof(variable)) >= sizeof(variable))
		return false;
	const char *value = getenv(variable);
	if (!value || !*value)
		return false;
	locale_t utf8 = newlocale(LC_CTYPE_MASK, "UTF-8", NULL);
	if (!utf8 || mbstowcs_l(name, value, 128, utf8) >= 128)
		name[0] = 0; /* A bad test override must never select the public ring. */
	if (utf8)
		freelocale(utf8);
	return true;
#else
	DWORD length = GetEnvironmentVariableW(key, name, 128);
	return length > 0 && length < 128;
#endif
}

void lm_resolve_ring_names(lm_ring_names *names)
{
	if (!environment_name(L"LIVEMIX_OBS_RING", names->master))
		wcscpy(names->master, LM_OBS_RING_NAME);
	const wchar_t *keys[2] = {L"LIVEMIX_OBS_PEER_RING", L"LIVEMIX_OBS_PEER2_RING"};
	const wchar_t *suffixes[2] = {L".Peer", L".Peer2"};
#ifndef __APPLE__
	const wchar_t *defaults[2] = {LM_OBS_PEER_RING_NAME, LM_OBS_PEER2_RING_NAME};
#endif
	for (unsigned i = 0; i < 2; ++i) {
		if (environment_name(keys[i], names->peer[i]))
			continue;
		/* Contract test bases are <=104 UTF-16 units, leaving suffix space. */
		if (*names->master && wcslen(names->master) + wcslen(suffixes[i]) < 128)
			wcscat(wcscpy(names->peer[i], names->master), suffixes[i]);
		else
#ifdef __APPLE__
			names->peer[i][0] = 0;
#else
			wcscpy(names->peer[i], defaults[i]);
#endif
	}
}
