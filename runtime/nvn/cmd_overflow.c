// Bound host-only command memory; 64-bit handles with a nonzero high word select a slot.
#include "cmd_overflow.h"
#ifndef MHGU_NO_NVNCMD_OVERFLOW
#include <stdlib.h>

#define SLOTS 8
static uint8_t *chunk[SLOTS];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

CmdRec *nvn_cmd_extra_at(uint64_t at) {
    uint64_t slot = (at >> 32) - 1;
    uint32_t off = (uint32_t)at;
    if (slot >= SLOTS || (off & 7) || off > CMD_EXTRA_SIZE - sizeof(CmdRec)) return NULL;
    uint8_t *mem = __atomic_load_n(&chunk[slot], __ATOMIC_ACQUIRE);
    return mem ? (CmdRec *)(mem + off) : NULL;
}

uint64_t nvn_cmd_overflow(NvnCmdBuf *cb, uint32_t size) {
    if (!cb->mem || cb->extra_used || size > CMD_EXTRA_SIZE - CMD_JUMP_RESERVE) return 0;
    if (!cb->extra_slot) {
        pthread_mutex_lock(&lock);
        for (unsigned i = 0; i < SLOTS; ++i) if (!chunk[i]) {
            uint8_t *mem = malloc(CMD_EXTRA_SIZE);
            if (mem) {
                __atomic_store_n(&chunk[i], mem, __ATOMIC_RELEASE);
                cb->extra_slot = i + 1;
            }
            break;
        }
        pthread_mutex_unlock(&lock);
    }
    if (!cb->extra_slot) return 0;
    cb->extra_used = true;
    cb->game_used = cb->used;
    static unsigned told;
    if (!__atomic_exchange_n(&told, 1, __ATOMIC_RELAXED))
        LOG("[nvn] command memory (%.1f MiB) filled: recording into up to %u MiB of extra room\n",
            cb->game_size / 1048576.0, CMD_EXTRA_SIZE >> 20);
    return (uint64_t)cb->extra_slot << 32;
}

void nvn_cmd_overflow_reset(NvnCmdBuf *cb, uint64_t size) {
    if (!cb->recording) {
        if (cb->game_size >= (1u << 20)) {
            static int level;
            uint64_t peak = cb->used, gs = cb->game_size;
            bool extra = cb->mem >> 32;
            int next = extra ? 4 + (int)(peak >> 21)
                             : peak * 10 >= gs * 9 ? 3 : peak * 4 >= gs * 3 ? 2 : peak * 2 >= gs ? 1 : 0;
            int old = __atomic_load_n(&level, __ATOMIC_RELAXED);
            while (next > old) {
                if (!__atomic_compare_exchange_n(&level, &old, next, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) continue;
                if (extra) LOG("[nvn] command memory used: %.1f MiB game + %.1f MiB extra\n", cb->game_used / 1048576.0, peak / 1048576.0);
                else LOG("[nvn] command memory used: %.1f of %.1f MiB (%d%%)\n", peak / 1048576.0, gs / 1048576.0, (int)(peak * 100 / gs));
                break;
            }
        }
        cb->extra_used = false;  // Lists were consumed synchronously before the game reuses its own memory.
    }
    cb->game_size = size;
}

void nvn_cmd_overflow_free(NvnCmdBuf *cb) {
    if (!cb || !cb->extra_slot) return;
    pthread_mutex_lock(&lock);
    free(__atomic_exchange_n(&chunk[cb->extra_slot - 1], NULL, __ATOMIC_ACQ_REL));
    pthread_mutex_unlock(&lock);
}
#endif
