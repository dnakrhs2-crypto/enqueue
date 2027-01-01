/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "receiver.h"
#include "lm_obs_protocol.h"
#include "lm_asrc.h"
#include "worker.h"

#include <math.h>
#ifdef __APPLE__
#include "lm_obs_mac.h"
#else
#include <sddl.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#define LM_OUTPUT_CHUNK 256
#define LM_MIN_RATE 8000
#define LM_MAX_RATE 384000
#define LM_TARGET_SECONDS 0.030
#define LM_MAX_TARGET_SECONDS 0.200
#define LM_HEADROOM_SECONDS 0.003
#define LM_HEADROOM_BUCKETS 201 /* Two seconds, in 10 ms buckets. */
#define LM_UNDERRUN_GROWTHS 20 /* At most 200 ms / 10 ms of provisional growth. */
#define LM_FADE_SECONDS 0.010
#define LM_DIAGNOSTIC_EVENTS 256
#define LM_SUMMARY_SECONDS 600
#define LM_RING_BYTES (sizeof(lm_obs_ring_header) + LM_OBS_CAPACITY_FRAMES * 2u * sizeof(float))

typedef struct lm_view {
	void *mapping;
	const lm_obs_ring_header *header;
	const float *pcm;
	struct lm_view *next;
} lm_view;

typedef struct lm_asrc_bank {
	lm_asrc *state;
	int64_t format;
} lm_asrc_bank;

typedef struct lm_fill_minimum {
	int64_t bucket;
	double relative_fill;
} lm_fill_minimum;

typedef struct lm_target_growth {
	int64_t when;
	double frames;
} lm_target_growth;

enum lm_event_kind { LM_EVENT_CONNECTION, LM_EVENT_EPOCH, LM_EVENT_RATE, LM_EVENT_UNDER,
	LM_EVENT_OVER, LM_EVENT_RESYNC, LM_EVENT_TARGET };

typedef struct lm_diagnostic_event {
	enum lm_event_kind kind;
	int64_t value, other;
} lm_diagnostic_event;

struct lm_connection {
	lm_connection_config config;
	wchar_t *ring_name, *readers_name, *metadata_name;
	int64_t frequency, next_probe;
	lm_thread thread;
#ifdef __APPLE__
	lm_flag stop;
#else
	HANDLE stop_event;
#endif
	lm_mutex receivers_lock;
	lm_receiver *receivers;
	lm_view *views;
	void *volatile published_view;
	void *readers_mapping;
	lm_obs_readers *presence;
	int slot;
	int64_t pid;
	volatile int64_t last_pull, last_kind, last_fill_us;
	bool rejected;
	bool alternate_log; /* management thread only */
	uint64_t next_receiver_id;
};

struct lm_receiver {
	lm_connection *connection;
	lm_receiver *next;
	lm_asrc_bank bank[2];
	volatile int64_t requested_format, ready_bank, active_bank;
	float *fifo;
	int fifo_frames;
	float output[LM_OUTPUT_CHUNK * 2];
	lm_drift drift;
	const lm_view *view;
	int64_t epoch, read_pos;
	int input_rate, output_rate;
	double target;
	lm_fill_minimum fill_minima[LM_HEADROOM_BUCKETS];
	lm_target_growth underrun_growth[LM_UNDERRUN_GROWTHS];
	int64_t playing_since, last_written, last_block;
	int64_t last_write_heartbeat;
	double pending_writer_wait, writer_headroom;
	bool online, playing, drift_valid, resync_requested;
	int fade_frames, fade_in, tail_left;
	float tail[2], last[2];
	volatile int64_t stat_fill_us, stat_target_us, stat_ppm_milli;
	volatile int64_t stat_under, stat_over, stat_resync, stat_epoch, stat_connected;
	volatile int64_t stat_format;
	/* Single audio producer / single manager consumer. No logger, allocation,
	 * locks or notifications on the producer. Publication protects each slot. */
	lm_diagnostic_event events[LM_DIAGNOSTIC_EVENTS];
	volatile int64_t event_write, event_read, event_lost;
	uint64_t diagnostic_id;
	int64_t next_summary, reported_lost; /* management thread only */
	bool logged_connected;
};

static int64_t qpc_now(void *context)
{
	(void)context;
	return lm_obs_ticks();
}

static int64_t connection_now(const lm_connection *c)
{
	return c->config.now(c->config.clock_context);
}

static void connection_log(lm_connection *c, enum lm_log_level level, const char *message)
{
	/* Distinct contents also prevent string pooling from merging the pointers.
	 * Alternate ALL lines, including consecutive summaries of several receivers. */
	static const char formats[2][32] = {"[livemix-obs] %s", "[livemix-obs] %s "};
	if (c->config.log) {
		c->config.log(c->config.log_context, level, formats[c->alternate_log ? 1 : 0], message);
		c->alternate_log = !c->alternate_log;
	}
}

static void queue_event(lm_receiver *r, enum lm_event_kind kind, int64_t value, int64_t other)
{
	int64_t write = lm_obs_load_acquire(&r->event_write);
	if (write - lm_obs_load_acquire(&r->event_read) >= LM_DIAGNOSTIC_EVENTS) {
		/* A stalled manager must never stall audio. Make any exhausted queue
		 * visible when the manager returns; lifetime counters remain exact. */
		lm_obs_store_release(&r->event_lost, lm_obs_load_acquire(&r->event_lost) + 1);
		return;
	}
	lm_diagnostic_event *event = &r->events[write % LM_DIAGNOSTIC_EVENTS];
	event->kind = kind;
	event->value = value;
	event->other = other;
	lm_obs_store_release(&r->event_write, write + 1);
}

static void increment_counter(lm_receiver *r, volatile int64_t *counter, enum lm_event_kind kind)
{
	int64_t value = lm_obs_load_acquire(counter) + 1;
	lm_obs_store_release(counter, value);
	queue_event(r, kind, value, 0);
}

static void set_connected(lm_receiver *r, bool connected)
{
	if (lm_obs_load_acquire(&r->stat_connected) == (int64_t)connected)
		return;
	lm_obs_store_release(&r->stat_connected, connected);
	queue_event(r, LM_EVENT_CONNECTION, connected, r->epoch);
}

static int64_t compare_exchange(volatile int64_t *value, int64_t next, int64_t expected)
{
#ifdef __APPLE__
	__atomic_compare_exchange_n(value, &expected, next, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
	return expected;
#else
	return InterlockedCompareExchange64((volatile LONG64 *)value, next, expected);
#endif
}

static lm_view *current_view(const lm_connection *c)
{
#ifdef __APPLE__
	return __atomic_load_n(&c->published_view, __ATOMIC_ACQUIRE);
#else
	return InterlockedCompareExchangePointer((PVOID volatile *)&c->published_view, NULL, NULL);
#endif
}

static void publish_view(lm_connection *c, lm_view *view)
{
#ifdef __APPLE__
	__atomic_store_n(&c->published_view, view, __ATOMIC_RELEASE);
#else
	InterlockedExchangePointer(&c->published_view, view);
#endif
}

static void close_mapping(void *mapping, const void *data)
{
#ifdef __APPLE__
	(void)data;
	lm_obs_mac_close(mapping);
#else
	if (data)
		UnmapViewOfFile(data);
	CloseHandle(mapping);
#endif
}

/* V1 has a fixed layout. Never follow data_offset or touch PCM until every
 * bound is checked and MapViewOfFile has accepted the entire declared size. */
static bool valid_header(const lm_obs_ring_header *h)
{
	return h->magic == LM_OBS_MAGIC && h->protocol_major == LM_OBS_PROTOCOL_MAJOR &&
	       h->header_bytes == sizeof(*h) && h->mapping_bytes == LM_RING_BYTES &&
	       h->data_offset == sizeof(*h) && h->channels == LM_OBS_CHANNELS &&
	       h->capacity_frames == LM_OBS_CAPACITY_FRAMES;
}

static bool live_header(const lm_connection *c, const lm_obs_ring_header *h, int64_t now)
{
	if (!valid_header(h) || lm_obs_load_acquire(&h->send_enabled) != 1 ||
	    lm_obs_load_acquire(&h->qpc_frequency) != c->frequency)
		return false;
	int64_t heartbeat = lm_obs_load_acquire(&h->heartbeat_qpc);
	int64_t rate = lm_obs_load_acquire(&h->sample_rate);
	/* A concurrently running writer may publish a heartbeat just after this
	 * callback sampled now. That is fresh audio, not a disconnection. */
	bool fresh = heartbeat > 0 && (heartbeat >= now ? heartbeat - now <= c->frequency / 2
						      : now - heartbeat <= c->frequency / 2);
	return fresh &&
	       rate >= LM_MIN_RATE && rate <= LM_MAX_RATE && lm_obs_load_acquire(&h->write_frames) >= 0;
}

bool lm_connection_read_metadata(const lm_connection *c, unsigned slot, lm_obs_metadata *snapshot)
{
	memset(snapshot, 0, sizeof(*snapshot));
	if (!c || slot < 1 || slot > 2)
		return false;
	const lm_view *audio = current_view(c);
	if (!audio || !live_header(c, audio->header, connection_now(c)))
		return false;
	int64_t writer = lm_obs_load_acquire(&audio->header->writer_pid);
	if (writer <= 0 || writer > UINT32_MAX)
		return false;
#ifdef __APPLE__
	lm_obs_mac_mapping *mapping = lm_obs_mac_open(c->metadata_name, LM_OBS_METADATA_BYTES, LM_OBS_READ);
	if (!mapping)
		return false;
	const lm_obs_metadata *view = mapping->data;
#else
	HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, c->metadata_name);
	if (!mapping)
		return false;
	const lm_obs_metadata *view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, LM_OBS_METADATA_BYTES);
#endif
	bool valid = false;
	lm_obs_metadata copy = {0};
	if (view) {
		int64_t sequence = lm_obs_load_acquire(&view->sequence);
		if (!(sequence & 1)) {
			memcpy(&copy, view, sizeof(copy));
			lm_obs_end_read();
			int64_t after = lm_obs_load_acquire(&view->sequence);
			valid = sequence == after && !(after & 1) && copy.sequence == sequence;
		}
	}
	close_mapping(mapping, view);
	if (!valid || copy.magic != LM_OBS_METADATA_MAGIC || copy.version != LM_OBS_METADATA_VERSION ||
	    copy.mapping_bytes != LM_OBS_METADATA_BYTES || copy.slot != slot || copy.writer_pid != (uint32_t)writer ||
	    copy.state > LM_OBS_PARTICIPANT_DISCONNECTED || copy.kind > LM_OBS_PARTICIPANT_WEB ||
	    copy.nickname_bytes > LM_OBS_METADATA_NICK_BYTES || copy.nickname_utf8[copy.nickname_bytes] != '\0' ||
	    memchr(copy.nickname_utf8, '\0', copy.nickname_bytes) != NULL ||
	    lm_obs_load_acquire(&audio->header->writer_pid) != writer || !live_header(c, audio->header, connection_now(c)))
		return false;
	*snapshot = copy;
	return true;
}

static void open_ring(lm_connection *c)
{
	/* Holding even one handle pins this session's named object across writer
	 * restarts. If it is temporarily invalid, retain it but stop publication. */
	if (c->views) {
		publish_view(c, valid_header(c->views->header) ? c->views : NULL);
		return;
	}
#ifdef __APPLE__
	lm_obs_mac_mapping *mapping = lm_obs_mac_open(c->ring_name, LM_RING_BYTES, LM_OBS_READ);
	if (!mapping)
		return;
	const lm_obs_ring_header *header = mapping->data;
#else
	HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, c->ring_name);
	if (!mapping)
		return;
	const lm_obs_ring_header *header = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(*header));
	bool valid = header && valid_header(header);
	if (header)
		UnmapViewOfFile(header); /* This inspection view was never published. */
	header = valid ? MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, LM_RING_BYTES) : NULL;
#endif
	if (!header || !valid_header(header)) {
		close_mapping(mapping, header);
		if (!c->rejected)
			connection_log(c, LM_LOG_WARNING, "Rejected an inconsistent audio mapping");
		c->rejected = true;
		return;
	}
	lm_view *view = calloc(1, sizeof(*view));
	if (!view) {
		close_mapping(mapping, header);
		return;
	}
	view->mapping = mapping;
	view->header = header;
	view->pcm = (const float *)((const unsigned char *)header + sizeof(*header));
	view->next = c->views;
	c->views = view;
	c->rejected = false;
	publish_view(c, view);
	connection_log(c, LM_LOG_INFO, "Connected to the LiveMix audio mapping");
}

#ifndef __APPLE__
static PSECURITY_DESCRIPTOR mapping_security(void)
{
	HANDLE token = NULL;
	TOKEN_USER *user = NULL;
	LPWSTR sid = NULL;
	PSECURITY_DESCRIPTOR descriptor = NULL;
	wchar_t sddl[256];
	DWORD bytes = 0;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
		return NULL;
	GetTokenInformation(token, TokenUser, NULL, 0, &bytes);
	user = malloc(bytes);
	if (user && GetTokenInformation(token, TokenUser, user, bytes, &bytes) &&
	    ConvertSidToStringSidW(user->User.Sid, &sid)) {
		int length = swprintf(sddl, 256, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;IU)(A;;GA;;;%ls)S:(ML;;NW;;;ME)", sid);
		if (length > 0 && length < 256)
			ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &descriptor, NULL);
	}
	if (sid)
		LocalFree(sid);
	free(user);
	CloseHandle(token);
	return descriptor;
}
#endif

static void open_presence(lm_connection *c)
{
	if (c->presence)
		return;
#ifdef __APPLE__
	lm_obs_mac_mapping *mapping = lm_obs_mac_open(c->readers_name, sizeof(lm_obs_readers), LM_OBS_PRESENCE);
	if (!mapping)
		return;
	lm_obs_readers *readers = mapping->data;
#else
	PSECURITY_DESCRIPTOR descriptor = mapping_security();
	if (!descriptor)
		return; /* Never fall back to a descriptor that blocks the other integrity level. */
	SECURITY_ATTRIBUTES attributes = {sizeof(attributes), descriptor, FALSE};
	HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &attributes, PAGE_READWRITE, 0,
					   sizeof(lm_obs_readers), c->readers_name);
	DWORD error = GetLastError();
	LocalFree(descriptor);
	if (!mapping)
		return;
	lm_obs_readers *readers = MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(*readers));
	if (readers && error != ERROR_ALREADY_EXISTS) {
		memset(readers, 0, sizeof(*readers));
		readers->protocol_major = LM_OBS_PROTOCOL_MAJOR;
		readers->slot_count = LM_OBS_MAX_READERS;
		InterlockedExchange((volatile LONG *)&readers->magic, (LONG)LM_OBS_MAGIC);
	}
	MemoryBarrier();
#endif
	if (!readers || readers->magic != LM_OBS_MAGIC || readers->protocol_major != LM_OBS_PROTOCOL_MAJOR ||
	    readers->slot_count != LM_OBS_MAX_READERS) {
		close_mapping(mapping, readers);
		return;
	}
	c->readers_mapping = mapping;
	c->presence = readers;
}

static bool slot_stale(const lm_connection *c, int64_t heartbeat, int64_t now)
{
	return now >= heartbeat && (double)(now - heartbeat) / (double)c->frequency > 10.0;
}

static void update_presence(lm_connection *c, int64_t now)
{
	open_presence(c);
	if (!c->presence)
		return;
	if (c->slot >= 0 && lm_obs_load_acquire(&c->presence->slot[c->slot].pid) != c->pid)
		c->slot = -1;
	if (c->slot < 0) {
		for (int i = 0; i < LM_OBS_MAX_READERS; ++i) {
			lm_obs_reader_slot *slot = &c->presence->slot[i];
			int64_t owner = lm_obs_load_acquire(&slot->pid);
			int64_t heartbeat = lm_obs_load_acquire(&slot->heartbeat_qpc);
			if (owner != 0 && !slot_stale(c, heartbeat, now))
				continue;
			if (compare_exchange(&slot->pid, -c->pid, owner) != owner)
				continue;
			/* Recheck after claiming the slot so a concurrent heartbeat wins. */
			if (owner != 0 && !slot_stale(c, lm_obs_load_acquire(&slot->heartbeat_qpc), now)) {
				lm_obs_store_release(&slot->pid, owner);
				continue;
			}
			lm_obs_store_release(&slot->heartbeat_qpc, 0);
			lm_obs_store_release(&slot->kind, 0);
			lm_obs_store_release(&slot->fill_us, 0);
			lm_obs_store_release(&slot->pid, c->pid);
			c->slot = i;
			break;
		}
	}
	int64_t pulled = lm_obs_load_acquire(&c->last_pull);
	if (c->slot >= 0 && pulled > 0 && now >= pulled && now - pulled <= c->frequency) {
		lm_obs_reader_slot *slot = &c->presence->slot[c->slot];
		if (compare_exchange(&slot->pid, -c->pid, c->pid) == c->pid) {
			lm_obs_store_release(&slot->kind, lm_obs_load_acquire(&c->last_kind));
			lm_obs_store_release(&slot->fill_us, lm_obs_load_acquire(&c->last_fill_us));
			lm_obs_store_release(&slot->heartbeat_qpc, pulled);
			lm_obs_store_release(&slot->pid, c->pid);
		}
	}
}

static int valid_output_rate(double rate)
{
	if (!isfinite(rate) || rate < LM_MIN_RATE || rate > LM_MAX_RATE || floor(rate) != rate)
		return 0;
	return (int)rate;
}

static int64_t format_key(int input_rate, int output_rate)
{
	return (int64_t)(((uint64_t)(uint32_t)input_rate << 32) | (uint32_t)output_rate);
}

static void prepare_formats(lm_connection *c)
{
	lm_lock(&c->receivers_lock);
	for (lm_receiver *r = c->receivers; r; r = r->next) {
		if (lm_obs_load_acquire(&r->ready_bank) >= 0)
			continue;
		/* A superseded preparation can be discarded without adoption. Only
		 * the active bank tells us which rate the callback can use now. */
		int active = (int)lm_obs_load_acquire(&r->active_bank);
		int64_t requested = lm_obs_load_acquire(&r->requested_format);
		if (requested == 0 || requested == r->bank[active].format)
			continue;
		int spare = 1 - active;
		int input_rate = (int)((uint64_t)requested >> 32);
		int output_rate = (int)((uint64_t)requested & UINT32_MAX);
		lm_asrc_init(r->bank[spare].state, 2, input_rate, output_rate);
		r->bank[spare].format = requested;
		lm_obs_store_release(&r->ready_bank, spare);
	}
	lm_unlock(&c->receivers_lock);
}

static void report_event(lm_receiver *r, const lm_diagnostic_event *event)
{
	char detail[160], message[256];
	const char *name = NULL;
	switch (event->kind) {
	case LM_EVENT_CONNECTION:
		if (r->logged_connected == (event->value != 0))
			return;
		r->logged_connected = event->value != 0;
		name = event->value ? "connect" : "disconnect";
		snprintf(detail, sizeof(detail), "epoch=%lld", (long long)event->other);
		break;
	case LM_EVENT_EPOCH:
		name = "epoch";
		snprintf(detail, sizeof(detail), "epoch=%lld", (long long)event->value);
		break;
	case LM_EVENT_RATE:
		name = "rate";
		snprintf(detail, sizeof(detail), "input=%lldHz output=%lldHz",
			 (long long)event->value, (long long)event->other);
		break;
	case LM_EVENT_TARGET:
		name = "target";
		snprintf(detail, sizeof(detail), "target=%.3fms", event->value / 1000.0);
		break;
	case LM_EVENT_UNDER:
	case LM_EVENT_OVER:
	case LM_EVENT_RESYNC:
		name = event->kind == LM_EVENT_UNDER ? "underrun" :
		       event->kind == LM_EVENT_OVER ? "overrun" : "resync";
		snprintf(detail, sizeof(detail), "count=%lld", (long long)event->value);
		break;
	}
	snprintf(message, sizeof(message), "receiver=%llu kind=%s event=%s %s",
		 (unsigned long long)r->diagnostic_id, "source", name, detail);
	connection_log(r->connection, LM_LOG_INFO, message);
}

static void report_receivers(lm_connection *c, int64_t now)
{
	lm_lock(&c->receivers_lock);
	for (lm_receiver *r = c->receivers; r; r = r->next) {
		int64_t read = lm_obs_load_acquire(&r->event_read);
		int64_t write = lm_obs_load_acquire(&r->event_write);
		while (read < write) {
			lm_diagnostic_event event = r->events[read % LM_DIAGNOSTIC_EVENTS];
			lm_obs_store_release(&r->event_read, ++read);
			report_event(r, &event);
		}
		lm_receiver_stats stats;
		lm_receiver_get_stats(r, &stats);
		/* Report a stopped/resumed writer even while the source worker is paused. */
		if (r->logged_connected != stats.connected) {
			lm_diagnostic_event event = {LM_EVENT_CONNECTION, stats.connected, stats.epoch};
			report_event(r, &event);
		}
		char message[512];
		const char *kind = "source";
		int64_t lost = lm_obs_load_acquire(&r->event_lost);
		if (lost != r->reported_lost) {
			snprintf(message, sizeof(message), "receiver=%llu kind=%s diagnostic queue overflow: lost=%lld",
				 (unsigned long long)r->diagnostic_id, kind, (long long)(lost - r->reported_lost));
			connection_log(c, LM_LOG_WARNING, message);
			r->reported_lost = lost;
		}
		if (now < r->next_summary)
			continue;
		r->next_summary = now + LM_SUMMARY_SECONDS * c->frequency;
		snprintf(message, sizeof(message), "receiver=%llu kind=%s summary connected=%d input=%dHz output=%dHz "
			 "fill=%.2fms target=%.2fms ppm=%.2f under=%llu over=%llu resync=%llu epoch=%lld",
			 (unsigned long long)r->diagnostic_id, kind, (int)stats.connected, stats.input_rate, stats.output_rate,
			 stats.fill_ms, stats.target_ms, stats.ppm, (unsigned long long)stats.underruns,
			 (unsigned long long)stats.overruns, (unsigned long long)stats.resyncs, (long long)stats.epoch);
		connection_log(c, LM_LOG_INFO, message);
	}
	lm_unlock(&c->receivers_lock);
}

void lm_connection_poll(lm_connection *c)
{
	if (!c)
		return;
	int64_t now = connection_now(c);
	if (now >= c->next_probe) {
		c->next_probe = now + c->frequency;
		open_ring(c);
		update_presence(c, now);
	}
	prepare_formats(c);
	report_receivers(c, now);
}

static LM_THREAD_RESULT connection_thread(void *opaque)
{
	lm_connection *c = opaque;
	do {
		lm_connection_poll(c);
#ifdef __APPLE__
		usleep(10000);
	} while (!lm_flag_get(&c->stop));
#else
	} while (WaitForSingleObject(c->stop_event, 10) == WAIT_TIMEOUT);
#endif
	return 0;
}

static wchar_t *duplicate_name(const wchar_t *name)
{
#ifdef __APPLE__
	return wcsdup(name);
#else
	return _wcsdup(name);
#endif
}

lm_connection *lm_connection_create(const lm_connection_config *config)
{
	lm_connection *c = calloc(1, sizeof(*c));
	if (!c)
		return NULL;
	if (config)
		c->config = *config;
	c->slot = -1;
	c->pid = lm_obs_pid();
#ifdef __APPLE__
	if (pthread_mutex_init(&c->receivers_lock, NULL) != 0) {
		free(c);
		return NULL;
	}
#else
	InitializeSRWLock(&c->receivers_lock);
	c->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!c->stop_event) {
		free(c);
		return NULL;
	}
#endif
	if (!c->config.now) {
		c->config.now = qpc_now;
		c->config.qpc_frequency = lm_obs_frequency();
	}
	c->frequency = c->config.qpc_frequency;
	c->ring_name = duplicate_name(c->config.ring_name ? c->config.ring_name : LM_OBS_RING_NAME);
	if (c->ring_name) {
		size_t count = wcslen(c->ring_name) + wcslen(LM_OBS_METADATA_SUFFIX) + 1;
		c->metadata_name = calloc(count, sizeof(wchar_t));
		if (c->metadata_name)
			wcscat(wcscpy(c->metadata_name, c->ring_name), LM_OBS_METADATA_SUFFIX);
	}
	if (c->config.readers_name) {
		c->readers_name = duplicate_name(c->config.readers_name);
	} else if (c->ring_name) {
		size_t count = wcslen(c->ring_name) + 9;
		c->readers_name = calloc(count, sizeof(wchar_t));
		if (c->readers_name)
			wcscat(wcscpy(c->readers_name, c->ring_name), L".Readers");
	}
	if (!c->ring_name || !*c->ring_name || !c->readers_name || !c->metadata_name || c->frequency <= 0 ||
	    c->frequency > INT64_C(1000000000000)) {
		lm_connection_destroy(c);
		return NULL;
	}
	lm_connection_poll(c);
	return c;
}

bool lm_connection_start(lm_connection *c)
{
	if (!c)
		return false;
	if (c->thread)
		return true;
	c->thread = lm_start_thread(connection_thread, c);
	return c->thread != NULL;
}

void lm_connection_destroy(lm_connection *c)
{
	if (!c)
		return;
	if (c->thread) {
#ifdef __APPLE__
		lm_flag_exchange(&c->stop, 1);
#else
		SetEvent(c->stop_event);
#endif
		lm_join_thread(c->thread);
	}
	if (c->presence) {
		if (c->slot >= 0) {
			lm_obs_reader_slot *slot = &c->presence->slot[c->slot];
			if (compare_exchange(&slot->pid, -c->pid, c->pid) == c->pid) {
				lm_obs_store_release(&slot->heartbeat_qpc, 0);
				lm_obs_store_release(&slot->kind, 0);
				lm_obs_store_release(&slot->fill_us, 0);
				lm_obs_store_release(&slot->pid, 0);
			}
		}
		close_mapping(c->readers_mapping, c->presence);
	}
	for (lm_view *view = c->views; view;) {
		lm_view *next = view->next;
		close_mapping(view->mapping, view->header);
		free(view);
		view = next;
	}
#ifdef __APPLE__
	pthread_mutex_destroy(&c->receivers_lock);
#else
	CloseHandle(c->stop_event);
#endif
	free(c->ring_name);
	free(c->readers_name);
	free(c->metadata_name);
	free(c);
}

lm_receiver *lm_receiver_create(lm_connection *c, double out_rate)
{
	int output_rate = valid_output_rate(out_rate);
	if (!c || !output_rate)
		return NULL;
	lm_receiver *r = calloc(1, sizeof(*r));
	if (!r)
		return NULL;
	r->connection = c;
	r->ready_bank = -1;
	r->fifo = malloc(LM_OBS_CAPACITY_FRAMES * 2u * sizeof(float));
	r->bank[0].state = malloc(lm_asrc_size(2));
	r->bank[1].state = malloc(lm_asrc_size(2));
	if (!r->fifo || !r->bank[0].state || !r->bank[1].state) {
		lm_receiver_destroy(r);
		return NULL;
	}
	int input_rate = 48000;
	lm_view *view = current_view(c);
	if (view && live_header(c, view->header, connection_now(c)))
		input_rate = (int)lm_obs_load_acquire(&view->header->sample_rate);
	lm_asrc_init(r->bank[0].state, 2, input_rate, output_rate);
	r->bank[0].format = format_key(input_rate, output_rate);
	r->requested_format = r->bank[0].format;
	r->output_rate = output_rate;
	r->stat_target_us = 30000;
	r->stat_format = format_key(0, output_rate);
	r->next_summary = connection_now(c) + LM_SUMMARY_SECONDS * c->frequency;
	r->fade_frames = (int)(out_rate * LM_FADE_SECONDS);
	lm_lock(&c->receivers_lock);
	r->diagnostic_id = ++c->next_receiver_id;
	r->next = c->receivers;
	c->receivers = r;
	lm_unlock(&c->receivers_lock);
	return r;
}

void lm_receiver_destroy(lm_receiver *r)
{
	if (!r)
		return;
	lm_connection *c = r->connection;
	lm_lock(&c->receivers_lock);
	lm_receiver **link = &c->receivers;
	while (*link && *link != r)
		link = &(*link)->next;
	if (*link)
		*link = r->next;
	lm_unlock(&c->receivers_lock);
	free(r->bank[0].state);
	free(r->bank[1].state);
	free(r->fifo);
	free(r);
}

static void start_tail(lm_receiver *r)
{
	r->tail[0] = r->last[0];
	r->tail[1] = r->last[1];
	r->tail_left = r->fade_frames;
	r->fade_in = 0;
}

static void begin_prefill(lm_receiver *r, int64_t written, bool fresh_only)
{
	if (r->playing)
		start_tail(r);
	r->playing = false;
	r->playing_since = 0;
	memset(r->fill_minima, 0, sizeof(r->fill_minima));
	r->fifo_frames = 0;
	lm_asrc *asrc = r->bank[(int)lm_obs_load_acquire(&r->active_bank)].state;
	int64_t queue_target = (int64_t)ceil(r->target - lm_asrc_latency_input_frames(asrc));
	r->read_pos = !fresh_only && written >= queue_target ? written - queue_target : written;
	/* At a new epoch, frames already written are fresh, even before target. */
	if (!fresh_only && written < queue_target)
		r->read_pos = 0;
	lm_obs_store_release(&r->stat_fill_us, 0);
}

static void emit(lm_receiver *r, float *left, float *right, const float *pcm, int frames)
{
	for (int i = 0; i < frames; ++i) {
		float gain = 0.0f;
		if (pcm) {
			if (r->fade_in < r->fade_frames)
				++r->fade_in;
			gain = (float)r->fade_in / (float)r->fade_frames;
		}
		float tail_gain = 0.0f;
		if (r->tail_left > 0) {
			--r->tail_left;
			tail_gain = (float)r->tail_left / (float)r->fade_frames;
		}
		r->last[0] = (pcm ? pcm[i * 2] * gain : 0.0f) + r->tail[0] * tail_gain;
		r->last[1] = (pcm ? pcm[i * 2 + 1] * gain : 0.0f) + r->tail[1] * tail_gain;
		left[i] = r->last[0];
		right[i] = r->last[1];
	}
}

static bool adopt_format(lm_receiver *r, int64_t format)
{
	lm_obs_store_release(&r->requested_format, format);
	int active = (int)lm_obs_load_acquire(&r->active_bank);
	int ready = (int)lm_obs_load_acquire(&r->ready_bank);
	if (ready >= 0) {
		if (r->bank[active].format != format && r->bank[ready].format == format)
			lm_obs_store_release(&r->active_bank, ready);
		/* Publishing the new active bank before releasing the ready bank keeps
		 * the manager from rebuilding an ASRC that the callback is using. */
		lm_obs_store_release(&r->ready_bank, -1);
	}
	active = (int)lm_obs_load_acquire(&r->active_bank);
	return r->bank[active].format == format;
}

static void record_fill(lm_receiver *r, double fill)
{
	int64_t fill_us = (int64_t)(fill * 1000000.0 / r->input_rate);
	lm_obs_store_release(&r->stat_fill_us, fill_us);
	lm_obs_store_release(&r->connection->last_fill_us, fill_us);
}

static void set_target(lm_receiver *r, double target)
{
	if (target == r->target)
		return;
	if (r->drift_valid) {
		/* Keep the integrator, correction and acquisition clock. Rebase the
		 * filtered error and gain scaling; update still applies its usual slew. */
		r->drift.lp -= target - r->target;
		r->drift.kp *= r->target / target;
		r->drift.ki *= r->target / target;
		r->drift.target = target;
	}
	r->target = target;
	memset(r->fill_minima, 0, sizeof(r->fill_minima));
	lm_obs_store_release(&r->stat_target_us, (int64_t)llround(target * 1000000.0 / r->input_rate));
	queue_event(r, LM_EVENT_TARGET, lm_obs_load_acquire(&r->stat_target_us), 0);
}

static void grow_target(lm_receiver *r, double seconds)
{
	/* At the highest supported rates the ring itself is smaller than 200 ms. */
	double limit = fmin(r->input_rate * LM_MAX_TARGET_SECONDS, LM_OBS_CAPACITY_FRAMES - 1.0);
	set_target(r, fmin(r->target + r->input_rate * seconds, limit));
}

static void settle_underrun_growth(lm_receiver *r, int64_t now)
{
	const lm_obs_ring_header *h = r->view ? r->view->header : NULL;
	if (!h || !valid_header(h) || lm_obs_load_acquire(&h->epoch) != r->epoch ||
	    lm_obs_load_acquire(&h->sample_rate) != r->input_rate)
		return;
	int64_t frequency = r->connection->frequency;
	int64_t heartbeat = lm_obs_load_acquire(&h->heartbeat_qpc);
	bool stale = heartbeat >= 0 && now > heartbeat && now - heartbeat > frequency / 2;
	double undo = 0.0;
	for (int i = 0; i < LM_UNDERRUN_GROWTHS; ++i) {
		lm_target_growth *growth = &r->underrun_growth[i];
		if (growth->frames == 0.0)
			continue;
		/* Check when the heartbeat became stale, even if pulls were paused.
		 * Each increment expires separately if several underruns occur. */
		if (stale && heartbeat - growth->when <= frequency / 2) {
			undo += growth->frames;
			growth->frames = 0.0;
		} else if (now >= growth->when && now - growth->when > frequency) {
			growth->frames = 0.0;
		}
	}
	if (undo > 0.0)
		set_target(r, r->target - undo);
}

static void grow_after_underrun(lm_receiver *r, int64_t now)
{
	double before = r->target;
	grow_target(r, 0.010);
	if (r->target == before)
		return;
	for (int i = 0; i < LM_UNDERRUN_GROWTHS; ++i) {
		if (r->underrun_growth[i].frames == 0.0) {
			r->underrun_growth[i].when = now;
			r->underrun_growth[i].frames = r->target - before;
			break;
		}
	}
}

static double writer_advance(lm_receiver *r, int64_t written, int64_t heartbeat, int64_t now)
{
	double age = now > heartbeat ? (double)(now - heartbeat) * r->input_rate / r->connection->frequency : 0.0;
	if (written > r->last_written) {
		int64_t block = written - r->last_written;
		r->last_block = block < LM_OBS_CAPACITY_FRAMES ? block : LM_OBS_CAPACITY_FRAMES - 1;
		/* Smoothing hides the time for which a block has not yet been
		 * published. Reserve that observed headroom only after more PCM
		 * confirms a live writer delay; an offline stall proves nothing
		 * about the buffer needed during normal playback. */
		if (heartbeat >= r->last_write_heartbeat &&
		    heartbeat - r->last_write_heartbeat <= r->connection->frequency / 2)
			r->writer_headroom = fmax(r->writer_headroom, r->pending_writer_wait);
		r->pending_writer_wait = 0.0;
		r->last_write_heartbeat = heartbeat;
	} else if (written < r->last_written) {
		r->last_block = 0;
		r->pending_writer_wait = r->writer_headroom = 0.0;
		r->last_write_heartbeat = heartbeat;
	}
	r->last_written = written;
	r->pending_writer_wait = fmax(r->pending_writer_wait, age);
	/* Only the controller's measurement is extrapolated. The ring reader,
	 * FIFO and prefill continue to use exclusively published audio frames. */
	return fmin(age, (double)r->last_block);
}

static void check_headroom(lm_receiver *r, double fill, int frames, int64_t now, int64_t heartbeat)
{
	if (!r->online || !r->playing || now < r->playing_since ||
	    now - r->playing_since < r->connection->frequency)
		return; /* Prefill, waits and the first second of playback are not steady audio. */
	if (now > heartbeat &&
	    (double)(now - heartbeat) * r->input_rate / r->connection->frequency > r->last_block)
		return; /* An overdue writer may be stopped; wait for confirmed live delay. */
	int64_t width = (r->connection->frequency + 99) / 100;
	int64_t bucket = now / width + 1; /* Zero denotes an unused entry. */
	lm_fill_minimum *sample = &r->fill_minima[bucket % LM_HEADROOM_BUCKETS];
	double relative_fill = fill - r->target - r->drift.lp;
	if (sample->bucket != bucket) {
		sample->bucket = bucket;
		sample->relative_fill = relative_fill;
	} else {
		sample->relative_fill = fmin(sample->relative_fill, relative_fill);
	}
	/* Project the observed minimum to the controller's target: subtract its
	 * filtered fill error while playing, and credit later target increases.
	 * This accounts for headroom already requested but not yet accumulated,
	 * and protects against the controller draining an initially fuller queue.
	 * Growth clears the window so an old minimum cannot request it again. The
	 * oldest bucket is retained until fully expired (at most 10 ms extra).
	 * Storage and work are bounded regardless of callback size or rate. */
	double minimum = relative_fill;
	for (int i = 0; i < LM_HEADROOM_BUCKETS; ++i) {
		const lm_fill_minimum *entry = &r->fill_minima[i];
		if (entry->bucket > 0 && bucket >= entry->bucket &&
		    bucket - entry->bucket <= 2 * r->connection->frequency / width)
			minimum = fmin(minimum, entry->relative_fill);
	}
	double required = r->input_rate * (frames / (double)r->output_rate + LM_HEADROOM_SECONDS);
	/* Unpublished block time and measured low fill are separate lower bounds,
	 * not additive: the same writer delay must not count twice. */
	if (fmin(minimum + r->target, r->target - r->writer_headroom) < required)
		grow_target(r, 0.005);
}

void lm_receiver_pull(lm_receiver *r, float *out_l, float *out_r, int frames, double out_rate)
{
	if (frames <= 0)
		return;
	int output_rate = valid_output_rate(out_rate);
	if (!r || !output_rate) {
		memset(out_l, 0, (size_t)frames * sizeof(float));
		memset(out_r, 0, (size_t)frames * sizeof(float));
		return;
	}
	lm_connection *c = r->connection;
	int64_t now = connection_now(c);
	lm_obs_store_release(&c->last_kind, 1); /* v1 presence: source */
	lm_obs_store_release(&c->last_pull, now);
	lm_view *view = current_view(c);
	settle_underrun_growth(r, now);
	if (!view || !live_header(c, view->header, now)) {
		if (r->online) {
			int64_t written = r->view ? lm_obs_load_acquire(&r->view->header->write_frames) : 0;
			begin_prefill(r, written >= 0 ? written : 0, true);
		}
		r->online = false;
		set_connected(r, false);
		emit(r, out_l, out_r, NULL, frames);
		return;
	}
	const lm_obs_ring_header *h = view->header;
	int64_t epoch = lm_obs_load_acquire(&h->epoch);
	int input_rate = (int)lm_obs_load_acquire(&h->sample_rate);
	int64_t written = lm_obs_load_acquire(&h->write_frames);
	if (input_rate < LM_MIN_RATE || input_rate > LM_MAX_RATE || written < 0 ||
	    lm_obs_load_acquire(&h->epoch) != epoch || !live_header(c, h, now)) {
		if (r->online)
			begin_prefill(r, written >= 0 ? written : 0, true);
		r->online = false;
		set_connected(r, false);
		emit(r, out_l, out_r, NULL, frames);
		return;
	}
	bool changed = view != r->view || epoch != r->epoch || input_rate != r->input_rate ||
		       output_rate != r->output_rate;
	if (changed || !r->online) {
		bool same_epoch = view == r->view && epoch == r->epoch;
		int64_t resume_position = r->read_pos;
		if (view != r->view || epoch != r->epoch)
			queue_event(r, LM_EVENT_EPOCH, epoch, 0);
		if (input_rate != r->input_rate || output_rate != r->output_rate)
			queue_event(r, LM_EVENT_RATE, input_rate, output_rate);
		if (!r->view || (changed && lm_obs_load_acquire(&r->stat_target_us) != 30000))
			queue_event(r, LM_EVENT_TARGET, 30000, 0);
		r->view = view;
		r->epoch = epoch;
		r->input_rate = input_rate;
		r->output_rate = output_rate;
		lm_obs_store_release(&r->stat_format, format_key(input_rate, output_rate));
		if (changed) {
			r->drift_valid = false;
			lm_obs_store_release(&r->stat_ppm_milli, 0);
			r->target = input_rate * LM_TARGET_SECONDS;
			r->last_written = written;
			r->last_block = 0;
			r->last_write_heartbeat = lm_obs_load_acquire(&h->heartbeat_qpc);
			r->pending_writer_wait = r->writer_headroom = 0.0;
			memset(r->underrun_growth, 0, sizeof(r->underrun_growth));
			lm_obs_store_release(&r->stat_target_us, 30000);
		}
		r->fade_frames = (int)(output_rate * LM_FADE_SECONDS);
		begin_prefill(r, written, false);
		if (!changed && same_epoch && !r->online)
			r->read_pos = resume_position; /* Reconnect cannot replay pre-stall/disabled audio. */
		r->online = true;
		lm_obs_store_release(&r->stat_epoch, epoch);
		increment_counter(r, &r->stat_resync, LM_EVENT_RESYNC);
		r->resync_requested = false; /* This prefill also satisfies a late-worker reset. */
	}
	set_connected(r, true);
	int64_t heartbeat = lm_obs_load_acquire(&h->heartbeat_qpc);
	double advance = writer_advance(r, written, heartbeat, now);
	if (!adopt_format(r, format_key(input_rate, output_rate))) {
		emit(r, out_l, out_r, NULL, frames);
		return;
	}
	lm_asrc *asrc = r->bank[(int)lm_obs_load_acquire(&r->active_bank)].state;
	if (r->resync_requested) {
		begin_prefill(r, written, false);
		increment_counter(r, &r->stat_resync, LM_EVENT_RESYNC);
		r->resync_requested = false;
	}
	int64_t reserved = lm_obs_load_acquire((const volatile int64_t *)h->reserved);
	if (written < r->read_pos || written - r->read_pos >= LM_OBS_CAPACITY_FRAMES ||
	    reserved - r->read_pos >= LM_OBS_CAPACITY_FRAMES) {
		increment_counter(r, &r->stat_over, LM_EVENT_OVER);
		increment_counter(r, &r->stat_resync, LM_EVENT_RESYNC);
		begin_prefill(r, written, false);
	}
	if (!r->playing) {
		double available = (double)(written - r->read_pos);
		record_fill(r, available);
		if (available < ceil(r->target - lm_asrc_latency_input_frames(asrc))) {
			emit(r, out_l, out_r, NULL, frames);
			return;
		}
		r->read_pos = written - (int64_t)ceil(r->target - lm_asrc_latency_input_frames(asrc));
		lm_asrc_reset(asrc);
		if (!r->drift_valid) {
			lm_drift_init(&r->drift, r->target, out_rate / frames);
			r->drift_valid = true;
		} else {
			/* A prefill changes queue position, not the two hardware clocks.
			 * Discard the old fill error; keep ppm, integral and acquisition age. */
			r->drift.lp = 0.0;
			r->drift.primed = 0;
		}
		lm_asrc_set_correction_ppm(asrc, r->drift.ppm);
		r->playing = true;
		r->playing_since = now;
		r->fade_in = 0;
	}
	double fill = (double)(written - r->read_pos) + advance + r->fifo_frames +
		      lm_asrc_latency_input_frames(asrc);
	record_fill(r, fill);
	double ppm = lm_drift_update(&r->drift, fill, frames / out_rate);
	lm_asrc_set_correction_ppm(asrc, ppm);
	lm_obs_store_release(&r->stat_ppm_milli, (int64_t)(ppm * 1000.0));
	int offset = 0;
	while (offset < frames) {
		if (!valid_header(h)) {
			begin_prefill(r, lm_obs_load_acquire(&h->write_frames), true);
			break;
		}
		int count = frames - offset;
		if (count > LM_OUTPUT_CHUNK)
			count = LM_OUTPUT_CHUNK;
		int32_t copied = lm_obs_read(h, view->pcm, epoch, &r->read_pos, r->fifo + r->fifo_frames * 2,
					    LM_OBS_CAPACITY_FRAMES - (uint32_t)r->fifo_frames);
		if (copied < 0) {
			if (lm_obs_load_acquire(&h->epoch) == epoch) {
				increment_counter(r, &r->stat_over, LM_EVENT_OVER);
				increment_counter(r, &r->stat_resync, LM_EVENT_RESYNC);
			}
			begin_prefill(r, lm_obs_load_acquire(&h->write_frames), false);
			break;
		}
		r->fifo_frames += copied;
		int used = 0;
		int made = lm_asrc_process(asrc, r->fifo, r->fifo_frames, &used, r->output, count);
		r->fifo_frames -= used;
		memmove(r->fifo, r->fifo + used * 2, (size_t)r->fifo_frames * 2u * sizeof(float));
		/* An epoch/rate/send change during the copy or convolution invalidates
		 * this chunk, even when the local FIFO alone supplied its samples. */
		if (lm_obs_load_acquire(&h->epoch) != epoch || lm_obs_load_acquire(&h->sample_rate) != input_rate ||
		    !live_header(c, h, now)) {
			begin_prefill(r, lm_obs_load_acquire(&h->write_frames), true);
			break;
		}
		emit(r, out_l + offset, out_r + offset, r->output, made);
		offset += made;
		if (made < count) {
			increment_counter(r, &r->stat_under, LM_EVENT_UNDER);
			increment_counter(r, &r->stat_resync, LM_EVENT_RESYNC);
			grow_after_underrun(r, now);
			begin_prefill(r, lm_obs_load_acquire(&h->write_frames), true);
			break;
		}
	}
	if (offset < frames)
		emit(r, out_l + offset, out_r + offset, NULL, frames - offset);
	else
		check_headroom(r, fill, frames, now, heartbeat); /* Only a fully played pull establishes headroom. */
}

void lm_receiver_resync(lm_receiver *r)
{
	if (r)
		r->resync_requested = true;
}

size_t lm_mix_stereo_for_layout(float *left, const float *right, int frames, size_t channels)
{
	if (channels != 1)
		return 2;
	for (int i = 0; i < frames; ++i)
		left[i] = (left[i] + right[i]) * 0.5f;
	return 1;
}

bool lm_receiver_connected(const lm_receiver *r)
{
	if (!r || !lm_obs_load_acquire(&r->stat_connected))
		return false;
	lm_view *view = current_view(r->connection);
	return view && live_header(r->connection, view->header, connection_now(r->connection));
}

void lm_receiver_get_stats(const lm_receiver *r, lm_receiver_stats *stats)
{
	memset(stats, 0, sizeof(*stats));
	if (!r)
		return;
	stats->fill_ms = (double)lm_obs_load_acquire(&r->stat_fill_us) / 1000.0;
	stats->target_ms = (double)lm_obs_load_acquire(&r->stat_target_us) / 1000.0;
	stats->ppm = (double)lm_obs_load_acquire(&r->stat_ppm_milli) / 1000.0;
	stats->underruns = (uint64_t)lm_obs_load_acquire(&r->stat_under);
	stats->overruns = (uint64_t)lm_obs_load_acquire(&r->stat_over);
	stats->resyncs = (uint64_t)lm_obs_load_acquire(&r->stat_resync);
	stats->epoch = lm_obs_load_acquire(&r->stat_epoch);
	int64_t format = lm_obs_load_acquire(&r->stat_format);
	stats->input_rate = (int)((uint64_t)format >> 32);
	stats->output_rate = (int)((uint64_t)format & UINT32_MAX);
	stats->connected = lm_receiver_connected(r);
}
