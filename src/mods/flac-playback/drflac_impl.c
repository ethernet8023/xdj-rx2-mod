/* drflac_impl.c — the dr_flac implementation translation unit.
 * Public-domain / MIT-0 (mackron/dr_libs). Compiled into flac_hook.so.
 * No stdio (we drive I/O via our own fd callbacks), no Ogg. */
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#include "thirdparty/dr_flac.h"
