/*
 * Copyright (C) 2026 M. Glargaard, aka graybox
 *
 * This software is provided "as-is", without any express or implied
 * warranty. In no event will the authors be held liable for any damages
 * arising from the use of this software.
 *
 * Permission is granted to anyone to use this software for any purpose,
 * including commercial applications, and to alter it and redistribute it
 * freely, subject to the following restrictions:
 *
 * 1. The origin of this software must not be misrepresented; you must not
 *    claim that you wrote the original software. If you use this software
 *    in a product, an acknowledgment in the product documentation would
 *    be appreciated but is not required.
 *
 * 2. Altered source versions must be plainly marked as such, and must not
 *    be misrepresented as being the original software.
 *
 * 3. This notice may not be removed or altered from any source distribution.
 */
/*
 * tinyvid - all tinyvid players in one program (make multi).
 *
 *   aviplay file.avi ...      (tinyvid run through a link of that name;
 *                             mp4play too, built with H264=1)
 *   tinyvid aviplay file ...  that player
 *   tinyvid file ...          each file with the player for it, AVI and
 *                             MPEG files mixed in one window
 *
 * Each file's first bytes tell which player (its name's extension only if
 * they don't). The options are the same for all: tinyvid -f film.mpg.
 *
 * aviplay.c and mpegplay.c are compiled with TINYVID_MULTI: no main() of
 * their own, and their sources are visible here.
 */
#include <string.h>
#include "player.h"

extern const struct source aviplay_source, mpegplay_source;

static const struct source *const all[] = { &aviplay_source, &mpegplay_source };
#define NALL ((int)(sizeof(all) / sizeof(all[0])))

/* Names tinyvid answers to: the players, and mp4play (aviplay with its
 * H.264 decoder, which tinyvid's aviplay has) */
#ifdef WITH_H264
extern const struct source mp4play_source;
static const struct source *const names[] = { &aviplay_source, &mpegplay_source,
                                              &mp4play_source };
#else
#define names all
#endif
#define NNAMES ((int)(sizeof(names) / sizeof(names[0])))

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static const struct source *by_name(const char *name)
{
    int i;
    for (i = 0; i < NNAMES; i++)
        if (strcmp(name, names[i]->name) == 0)
            return names[i];
    return NULL;
}

int main(int argc, char **argv)
{
    const struct source *s = by_name(base_name(argv[0]));

    if (s)                              /* run as aviplay / mpegplay */
        return player_main(argc, argv, s);
    if (argc > 1 && (s = by_name(argv[1])) != NULL) {
        argv[1] = argv[0];              /* tinyvid aviplay file ... */
        return player_main(argc - 1, argv + 1, s);
    }
    return player_main_multi(argc, argv, "tinyvid", all, NALL);
}
