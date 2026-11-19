/*
PATCH (community patch v1.21p12): raw deflate decoding for kpded2's
compressed packets (svc 25) and downloads (svc 26), with miniz's tinfl
(MIT licence; the copy in client/miniz comes from Yamagi Quake II, the only
change being that miniz_tinfl.c includes miniz_tinfl.h instead of miniz.h).
*/
#define MINIZ_NO_STDIO
#include "miniz/miniz_tinfl.c"
