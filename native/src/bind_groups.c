/* Keeps Dawn's Direct3D 12 sampler cache safe to use from two threads.

   Aurora makes bind groups (the textures and samplers a draw uses) on the thread that records the game's drawing and on
   the one that renders, and throws old ones away as it goes. Dawn gives every set of samplers one entry in a cache that
   has no lock of its own: if one thread frees the last group of a set while the other looks through the cache, the
   program crashes in CreateBindGroup. It's rare, and likelier on a busy PC. Dawn's own lock for the whole device
   ("implicit device synchronization") cures it too, but slowed the game by a third and would hold up drawing while a
   shader is made.

   So groups are made one at a time here, and one group of each sampler set is held for good: then no entry is ever
   freed. A game has few sets. The held groups use the first texture seen in their layout (for the game's own draws
   that's aurora's blank one), so no other texture is kept. Aurora comes prebuilt, so the linker sends its calls through
   here (--wrap in game.mk). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#define MAX_ENTRIES 32
#define MAX_LAYOUTS 32
#define MAX_SETS 4096 /* a power of two */

typedef struct { /* webgpu.h's WGPUBindGroupEntry */
    void* next;
    uint32_t binding;
    void* buffer;
    uint64_t offset, size;
    void* sampler;
    void* view;
} Entry;

typedef struct { /* webgpu.h's WGPUBindGroupDescriptor */
    void* next;
    const char* label;
    size_t label_length;
    void* layout;
    size_t count;
    const Entry* entries;
} Descriptor;

void* __real_wgpuDeviceCreateBindGroup(void* device, const Descriptor* descriptor);
void wgpuBindGroupAddRef(void* group);

static SRWLOCK lock = SRWLOCK_INIT;
static struct {
    void *layout, *view;
} layouts[MAX_LAYOUTS];
static unsigned layout_count, set_count;
static uint64_t sets[MAX_SETS]; /* hashes of the layout and samplers; 0 is empty */

unsigned bind_group_sets(void) { return set_count; }

/* TRUE the first time a set is seen; the table is never more than three quarters full. */
static int new_set(uint64_t key) {
    if (!key) key = 1;
    uint32_t at = (uint32_t)(key >> 32) & (MAX_SETS - 1);
    while (sets[at]) {
        if (sets[at] == key) return 0;
        at = (at + 1) & (MAX_SETS - 1);
    }
    if (set_count >= MAX_SETS / 4 * 3) return 0;
    sets[at] = key;
    set_count++;
    return 1;
}

static void hold(void* device, const Descriptor* d, void* group) {
    uint64_t key = ((uint64_t)(uintptr_t)d->layout ^ 0x9E3779B97F4A7C15u) * 0xFF51AFD7ED558CCDu;
    int samplers = 0;
    void* view = NULL;
    for (size_t i = 0; i < d->count; i++) {
        if (d->entries[i].sampler) {
            key = (key ^ (key >> 29) ^ (uint64_t)(uintptr_t)d->entries[i].sampler) * 0x9FB21C651E98DF25u;
            samplers++;
        }
        if (!view) view = d->entries[i].view;
    }
    if (!samplers || d->count > MAX_ENTRIES || !new_set(key ^ (key >> 32))) return;
    unsigned l = 0;
    while (l < layout_count && layouts[l].layout != d->layout) l++;
    if (l == layout_count) { /* the layout's first group: hold it as it is */
        if (layout_count < MAX_LAYOUTS) {
            layouts[l].layout = d->layout;
            layouts[l].view = view;
            layout_count++;
        }
        wgpuBindGroupAddRef(group);
        return;
    }
    Entry entries[MAX_ENTRIES];
    memcpy(entries, d->entries, d->count * sizeof entries[0]);
    for (size_t i = 0; i < d->count; i++)
        if (entries[i].view) entries[i].view = layouts[l].view;
    Descriptor held = *d;
    held.entries = entries;
    __real_wgpuDeviceCreateBindGroup(device, &held); /* never released */
}

void* __wrap_wgpuDeviceCreateBindGroup(void* device, const Descriptor* descriptor) {
    AcquireSRWLockExclusive(&lock);
    void* group = __real_wgpuDeviceCreateBindGroup(device, descriptor);
    if (group) hold(device, descriptor, group);
    ReleaseSRWLockExclusive(&lock);
    return group;
}
