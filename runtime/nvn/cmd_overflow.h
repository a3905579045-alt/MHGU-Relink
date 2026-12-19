#pragma once
#include "nvn.h"

#define CMD_JUMP_RESERVE (sizeof(CmdRec) + 8)
#ifdef MHGU_NO_NVNCMD_OVERFLOW
static inline uint64_t nvn_cmd_overflow(NvnCmdBuf *cb, uint32_t size) { (void)cb; (void)size; return 0; }
static inline void nvn_cmd_overflow_reset(NvnCmdBuf *cb, uint64_t size) { (void)cb; (void)size; }
static inline void nvn_cmd_overflow_free(NvnCmdBuf *cb) { (void)cb; }
static inline CmdRec *nvn_cmd_at(uint64_t at) { return (CmdRec *)G2H((uint32_t)at); }
#else
#define CMD_EXTRA_SIZE (8u << 20)
uint64_t nvn_cmd_overflow(NvnCmdBuf *cb, uint32_t size);
void nvn_cmd_overflow_reset(NvnCmdBuf *cb, uint64_t size);
void nvn_cmd_overflow_free(NvnCmdBuf *cb);
CmdRec *nvn_cmd_extra_at(uint64_t at);
static inline CmdRec *nvn_cmd_at(uint64_t at) { return at >> 32 ? nvn_cmd_extra_at(at) : (CmdRec *)G2H((uint32_t)at); }
#endif
