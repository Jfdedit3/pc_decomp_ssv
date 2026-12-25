/* Empty workshop table. Crashday's steam_workshop.inc is not part of this port. */
#include <stdint.h>
#include <string.h>

typedef struct {
    uint64_t id, size, updated;
    char relative[192], host[2048];
    int track;
} workshop_entry;

static workshop_entry *workshop_entries;
static unsigned workshop_count;
static int workshop_valid, workshop_disabled;
static char workshop_root[2048];

static int workshop_under(const char *path)
{
    (void)path;
    return 0;
}

static void workshop_snapshot(void)
{
    workshop_entries = NULL;
    workshop_count = 0;
    workshop_valid = 0;
    workshop_disabled = 1;
    workshop_root[0] = 0;
}

static const workshop_entry *workshop_track(const char *windows)
{
    (void)windows;
    return NULL;
}
