/* SPDX-License-Identifier: CC-BY-NC-SA-4.0 */
/* dr_wav implementation as its own translation unit (keeps flac_hook.c light). */
#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO          /* we feed it a plain fd via callbacks, no fopen */
#include "thirdparty/dr_wav.h"
