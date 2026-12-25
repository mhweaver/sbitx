#include "ptt_watchdog.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

uint64_t ptt_wd_monotonic_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

uint32_t ptt_wd_clamp_ttl(uint32_t ttl_ms)
{
	if (ttl_ms == 0)
		return PTT_WD_DEFAULT_TTL_MS;
	if (ttl_ms < PTT_WD_MIN_TTL_MS)
		return PTT_WD_MIN_TTL_MS;
	if (ttl_ms > PTT_WD_MAX_TTL_MS)
		return PTT_WD_MAX_TTL_MS;
	return ttl_ms;
}

const char *ptt_source_name(ptt_source_t src)
{
	switch (src) {
		case PTT_SRC_REMOTE_WS: return "remote_ws";
		case PTT_SRC_RIGCTLD:   return "rigctld";
		case PTT_SRC_MODEM:     return "modem";
		case PTT_SRC_HW_PTT:    return "hw_ptt";
		default:                return "none";
	}
}

void ptt_wd_init(ptt_watchdog_t *wd, uint32_t default_ttl_ms)
{
	memset(wd, 0, sizeof(*wd));
	pthread_mutex_init(&wd->mu, NULL);
	wd->default_ttl_ms = ptt_wd_clamp_ttl(default_ttl_ms);
}

void ptt_wd_destroy(ptt_watchdog_t *wd)
{
	pthread_mutex_destroy(&wd->mu);
}

void ptt_wd_set_default_ttl(ptt_watchdog_t *wd, uint32_t ttl_ms)
{
	pthread_mutex_lock(&wd->mu);
	wd->default_ttl_ms = ptt_wd_clamp_ttl(ttl_ms);
	pthread_mutex_unlock(&wd->mu);
}

uint32_t ptt_wd_get_default_ttl(ptt_watchdog_t *wd)
{
	pthread_mutex_lock(&wd->mu);
	uint32_t ttl = wd->default_ttl_ms;
	pthread_mutex_unlock(&wd->mu);
	return ttl;
}

int ptt_wd_acquire(ptt_watchdog_t *wd, ptt_source_t source, const char *owner_id,
                   uint32_t requested_ttl_ms, bool is_tune,
                   char *out_lease_id, size_t out_lease_sz,
                   uint32_t *out_granted_ttl_ms)
{
	if (!owner_id || !owner_id[0])
		return -1;

	pthread_mutex_lock(&wd->mu);
	if (wd->active && strcmp(wd->owner_id, owner_id) != 0) {
		pthread_mutex_unlock(&wd->mu);
		return -1;
	}

	uint64_t now = ptt_wd_monotonic_ms();
	uint32_t ttl = requested_ttl_ms > 0 ? ptt_wd_clamp_ttl(requested_ttl_ms) : wd->default_ttl_ms;

	wd->active = true;
	wd->is_tune = is_tune;
	wd->source = source;
	snprintf(wd->owner_id, sizeof(wd->owner_id), "%s", owner_id);
	wd->lease_counter++;
	snprintf(wd->lease_id, sizeof(wd->lease_id), "lease-%llu", (unsigned long long)wd->lease_counter);
	wd->active_ttl_ms = ttl;
	wd->acquired_ms = now;
	wd->last_heartbeat_ms = now;

	if (out_lease_id && out_lease_sz > 0)
		snprintf(out_lease_id, out_lease_sz, "%s", wd->lease_id);
	if (out_granted_ttl_ms)
		*out_granted_ttl_ms = ttl;

	pthread_mutex_unlock(&wd->mu);
	return 0;
}

int ptt_wd_heartbeat(ptt_watchdog_t *wd, const char *owner_id, const char *lease_id)
{
	if (!owner_id || !owner_id[0])
		return -1;

	pthread_mutex_lock(&wd->mu);
	if (!wd->active || strcmp(wd->owner_id, owner_id) != 0) {
		pthread_mutex_unlock(&wd->mu);
		return -1;
	}
	if (lease_id && lease_id[0] && strcmp(wd->lease_id, lease_id) != 0) {
		pthread_mutex_unlock(&wd->mu);
		return -1;
	}
	wd->last_heartbeat_ms = ptt_wd_monotonic_ms();
	pthread_mutex_unlock(&wd->mu);
	return 0;
}

bool ptt_wd_is_owner(ptt_watchdog_t *wd, const char *owner_id)
{
	if (!owner_id || !owner_id[0])
		return false;
	pthread_mutex_lock(&wd->mu);
	bool ok = wd->active && strcmp(wd->owner_id, owner_id) == 0;
	pthread_mutex_unlock(&wd->mu);
	return ok;
}

int ptt_wd_release(ptt_watchdog_t *wd, const char *owner_id, const char *lease_id)
{
	if (!owner_id || !owner_id[0])
		return -1;

	pthread_mutex_lock(&wd->mu);
	if (!wd->active) {
		pthread_mutex_unlock(&wd->mu);
		return 0;
	}
	if (strcmp(wd->owner_id, owner_id) != 0) {
		pthread_mutex_unlock(&wd->mu);
		return -1;
	}
	if (lease_id && lease_id[0] && strcmp(wd->lease_id, lease_id) != 0) {
		pthread_mutex_unlock(&wd->mu);
		return -1;
	}
	wd->active = false;
	wd->is_tune = false;
	wd->source = PTT_SRC_NONE;
	wd->owner_id[0] = '\0';
	wd->lease_id[0] = '\0';
	pthread_mutex_unlock(&wd->mu);
	return 0;
}

static void record_trip_locked(ptt_watchdog_t *wd, const char *reason, uint64_t elapsed,
                               ptt_wd_trip_t *trip)
{
	if (trip) {
		memset(trip, 0, sizeof(*trip));
		trip->tripped = true;
		snprintf(trip->reason, sizeof(trip->reason), "%s", reason);
		snprintf(trip->previous_owner, sizeof(trip->previous_owner), "%s", wd->owner_id);
		trip->elapsed_ms = elapsed;
		trip->ttl_ms = wd->active_ttl_ms;
	}
	wd->trip_count++;
	snprintf(wd->last_trip_reason, sizeof(wd->last_trip_reason), "%s", reason);
	wd->active = false;
	wd->is_tune = false;
	wd->source = PTT_SRC_NONE;
	wd->owner_id[0] = '\0';
	wd->lease_id[0] = '\0';
}

bool ptt_wd_owner_disconnected(ptt_watchdog_t *wd, const char *owner_id, ptt_wd_trip_t *trip)
{
	if (!owner_id || !owner_id[0])
		return false;

	pthread_mutex_lock(&wd->mu);
	if (!wd->active || strcmp(wd->owner_id, owner_id) != 0) {
		pthread_mutex_unlock(&wd->mu);
		return false;
	}
	uint64_t elapsed = ptt_wd_monotonic_ms() - wd->last_heartbeat_ms;
	record_trip_locked(wd, "socket_closed", elapsed, trip);
	pthread_mutex_unlock(&wd->mu);
	return true;
}

bool ptt_wd_poll(ptt_watchdog_t *wd, ptt_wd_trip_t *trip)
{
	pthread_mutex_lock(&wd->mu);
	/* Hardware PTT and modem-timed slots manage their own drop; remote WS/rigctld leases
	 * are hard-timed by the server-side dead-man watchdog. */
	if (!wd->active || (wd->source != PTT_SRC_REMOTE_WS && wd->source != PTT_SRC_RIGCTLD)) {
		pthread_mutex_unlock(&wd->mu);
		return false;
	}
	uint64_t now = ptt_wd_monotonic_ms();
	uint64_t elapsed = now >= wd->last_heartbeat_ms ? (now - wd->last_heartbeat_ms) : 0;
	if (elapsed >= wd->active_ttl_ms) {
		record_trip_locked(wd, "heartbeat_timeout", elapsed, trip);
		pthread_mutex_unlock(&wd->mu);
		return true;
	}
	pthread_mutex_unlock(&wd->mu);
	return false;
}

bool ptt_wd_force_trip(ptt_watchdog_t *wd, const char *reason, ptt_wd_trip_t *trip)
{
	pthread_mutex_lock(&wd->mu);
	if (!wd->active) {
		pthread_mutex_unlock(&wd->mu);
		return false;
	}
	uint64_t now = ptt_wd_monotonic_ms();
	uint64_t elapsed = now >= wd->last_heartbeat_ms ? (now - wd->last_heartbeat_ms) : 0;
	record_trip_locked(wd, reason ? reason : "forced", elapsed, trip);
	pthread_mutex_unlock(&wd->mu);
	return true;
}

void ptt_wd_snapshot(ptt_watchdog_t *wd, bool *active, bool *is_tune,
                     ptt_source_t *source, char *owner_buf, size_t owner_sz,
                     uint32_t *ttl_ms, uint64_t *remaining_ms,
                     uint64_t *trip_count, char *last_reason, size_t reason_sz)
{
	pthread_mutex_lock(&wd->mu);
	uint64_t now = ptt_wd_monotonic_ms();
	if (active) *active = wd->active;
	if (is_tune) *is_tune = wd->is_tune;
	if (source) *source = wd->source;
	if (owner_buf && owner_sz > 0) snprintf(owner_buf, owner_sz, "%s", wd->owner_id);
	if (ttl_ms) *ttl_ms = wd->active ? wd->active_ttl_ms : wd->default_ttl_ms;
	if (remaining_ms) {
		if (!wd->active) {
			*remaining_ms = 0;
		} else {
			uint64_t elapsed = now >= wd->last_heartbeat_ms ? (now - wd->last_heartbeat_ms) : 0;
			*remaining_ms = elapsed >= wd->active_ttl_ms ? 0 : (wd->active_ttl_ms - elapsed);
		}
	}
	if (trip_count) *trip_count = wd->trip_count;
	if (last_reason && reason_sz > 0) snprintf(last_reason, reason_sz, "%s", wd->last_trip_reason);
	pthread_mutex_unlock(&wd->mu);
}
