#pragma once

#include "os.h"

// Minimal formatting helpers that avoid stdio.

void fmt_write_str(OsFile fd, const char* s);
void fmt_write_u32(OsFile fd, uint32_t v);
void fmt_write_u64(OsFile fd, uint64_t v);
void fmt_write_size(OsFile fd, size_t v);
void fmt_write_i32(OsFile fd, int32_t v);
void fmt_write_fourcc(OsFile fd, uint32_t fourcc_le);
void fmt_write_nl(OsFile fd);
