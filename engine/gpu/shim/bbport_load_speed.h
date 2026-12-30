// SPDX-License-Identifier: GPL-3.0-or-later
// Load speed (0.8.1, research/reload081.md section 5): shorter loading screens by engine changes, each with a kill switch.
//   BB_LOAD_WORKERS=N   the resource post-processor threads (the game starts 3). Default (0.8.1): min(4, max(3, usable
//                       CPUs - 2)), bbport.ini load_workers=0 or BB_LOAD_WORKERS=0 = the game's own count; N = 4..8 wins.
//   BB_FAST_INFLATE=0   the engine's zlib 1.2.3 inflate is the game's own (default: zlib-ng, bbport_fast_inflate.h).
//   BB_LOAD_SKIP_DAMAGED=0  a file whose packed data is damaged is only named, and its load waits for ever as in the game
//                       (default: a picture file is left out, a converted copy is replaced by the original, any other
//                       file stops the load with a note on the screen; runtime_file.c runtime_file_note_damaged).
#pragma once

namespace BbLoadSpeed {
/// bbgpu_patch_image, after coop::HooksInit: reads the switches and installs the hooks.
void Install();
/// One line on the resource post-processor threads for the loading screen watchdog (bbport_load_trace.cpp): their
/// count and, per thread, the open decompress units, the queued decrypt / decompress chunks and the accepting flag.
/// Empty when the resource manager is not up. Reads the game's memory without locks (a diagnostic).
void DescribeWorkers(char* out, unsigned long size);
/// The watchdog's look at every open decompress stream (every 250 ms while the loading screen is up), so a report can say
/// how long a stream has not moved. The watchdog's thread only.
void SampleStreams(unsigned long long now_ns);
/// The state behind a load that stands still, one line each (`prefix` first): every open stream (its file, bytes
/// unpacked, the last chunk, how long unchanged), the streams no post-processor owns, the file loaders' queues and gates.
void ReportStreams(const char* prefix, unsigned long long now_ns);
/// The last result code the game's file manager got for a file (its cap's address), 0 = none seen.
int LastFileResult(unsigned long long cap);
} // namespace BbLoadSpeed
