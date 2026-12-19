#pragma once
#include <3ds.h>
#include <stdbool.h>
#include <stddef.h>

// a forwarder (HOME menu icon) for this ROM path is installed: its title ID
bool fwdFind(const char *romPath, u64 *tid);
// builds and installs one; icon48: 48x48 RGBA
bool fwdInstall(const char *romPath, const char *title, const u8 *icon48, u64 *tid, char *err, size_t errSize);
bool fwdRemove(u64 tid, char *err, size_t errSize);
