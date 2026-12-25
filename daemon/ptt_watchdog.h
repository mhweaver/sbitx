#ifndef SBITXD_PTT_WATCHDOG_H
#define SBITXD_PTT_WATCHDOG_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#define PTT_WD_DEFAULT_TTL_MS 5000
#define PTT_WD_MIN_TTL_MS     1000
#define PTT_WD_MAX_TTL_MS     15000

typedef enum {
	PTT_SRC_NONE = 0,
	PTT_SRC_REMOTE_WS,
	PTT_SRC_RIGCTLD,
	PTT_SRC_MODEM,
	PTT_SRC_HW_PTT
} ptt_source_t;

typedef struct {
	bool tripped;
	char reason[32];
	char previous_owner[48];
	uint64_t elapsed_ms;
	uint32_t ttl_ms;
} ptt_wd_trip_t;

typedef struct {
	pthread_mutex_t mu;
	bool active;
	bool is_tune;
	ptt_source_t source;
	char owner_id[48];
	char lease_id[48];
	uint32_t default_ttl_ms;
	uint32_t active_ttl_ms;
	uint64_t acquired_ms;
	uint64_t last_heartbeat_ms;
	uint64_t lease_counter;
	uint64_t trip_count;
	char last_trip_reason[32];
} ptt_watchdog_t;

uint64_t ptt_wd_monotonic_ms(void);
uint32_t ptt_wd_clamp_ttl(uint32_t ttl_ms);
const char *ptt_source_name(ptt_source_t src);

void ptt_wd_init(ptt_watchdog_t *wd, uint32_t default_ttl_ms);
void ptt_wd_destroy(ptt_watchdog_t *wd);
void ptt_wd_set_default_ttl(ptt_watchdog_t *wd, uint32_t ttl_ms);
uint32_t ptt_wd_get_default_ttl(ptt_watchdog_t *wd);

/* Returns 0 on grant, -1 if busy (another owner holds TX) */
int ptt_wd_acquire(ptt_watchdog_t *wd, ptt_source_t source, const char *owner_id,
                   uint32_t requested_ttl_ms, bool is_tune,
                   char *out_lease_id, size_t out_lease_sz,
                   uint32_t *out_granted_ttl_ms);

/* Returns 0 on success, -1 if not active or owner/lease mismatch */
int ptt_wd_heartbeat(ptt_watchdog_t *wd, const char *owner_id, const char *lease_id);

/* Returns true if this session currently owns the active TX lease */
bool ptt_wd_is_owner(ptt_watchdog_t *wd, const char *owner_id);

/* Returns 0 if released (or already released by owner), -1 if owned by someone else */
int ptt_wd_release(ptt_watchdog_t *wd, const char *owner_id, const char *lease_id);

/* Immediately drops lease if owner_id holds TX; returns true if TX must be unkeyed */
bool ptt_wd_owner_disconnected(ptt_watchdog_t *wd, const char *owner_id, ptt_wd_trip_t *trip);

/* Periodic monotonic check; returns true if lease expired and TX must be unkeyed */
bool ptt_wd_poll(ptt_watchdog_t *wd, ptt_wd_trip_t *trip);

/* Unconditional safety drop (SWR trip or daemon shutdown); returns true if TX was active */
bool ptt_wd_force_trip(ptt_watchdog_t *wd, const char *reason, ptt_wd_trip_t *trip);

void ptt_wd_snapshot(ptt_watchdog_t *wd, bool *active, bool *is_tune,
                     ptt_source_t *source, char *owner_buf, size_t owner_sz,
                     uint32_t *ttl_ms, uint64_t *remaining_ms,
                     uint64_t *trip_count, char *last_reason, size_t reason_sz);

#endif /* SBITXD_PTT_WATCHDOG_H */
