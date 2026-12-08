/* The launcher as a library for an app that runs the game in the same process (iOS: docs/IOS.md, docs/LAUNCHER.md "In an
 * app"). Plain C, so the app's shim and the launcher share no C++ names: the library is linked as one object whose only
 * exported symbol is sa_launcher_run (launcher/CMakeLists.txt, "sealed"), and the game's own `platform::` and friends
 * cannot clash with the launcher's. */
#ifndef SA_LAUNCHER_EMBED_H
#define SA_LAUNCHER_EMBED_H

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*sa_launcher_pick_done)(void *ctx, const char *path); /* path: NULL when the player cancelled */

typedef struct sa_launcher_host
{
    void *user;
    /* The system's document picker: `folder` 0 picks a file of one of `extensions` (";"-separated, no dots: "iso";
     * empty: any), 1 picks a folder. Calls done(ctx, path) once, on the main thread, with the path or NULL; before
     * returning or later, while the launcher keeps drawing. The host keeps access to what it returned (a
     * security-scoped URL) for as long as the app runs. */
    void (*pick)(void *user, int folder, const char *title, const char *extensions, sa_launcher_pick_done done, void *ctx);
    /* The system's share sheet for files (the launcher's "Report a problem"): `count` absolute paths, a mime hint, a title.
     * Returns 1 when the sheet is up (or queued to the main thread), 0 when it could not be shown. May be NULL: the launcher
     * then offers no Share button. Any thread. Nothing is uploaded by the launcher: the player chooses where the files go. */
    int (*share)(void *user, const char *const *paths, int count, const char *mime, const char *title);
} sa_launcher_host;

typedef struct sa_launcher_result
{
    int play;           /* 1: Play was chosen; the host goes on to the game. 0: the player closed the launcher */
    char disc[2048];    /* the disc image Play was chosen with */
} sa_launcher_result;

/* Runs the launcher's screens (the phone set, `Caps::ios`) in this process until Play or close. On Play the environment
 * the game is told to start with (the native drawing paths of Settings) is already set. Returns 0, or a non-zero code
 * when the launcher could not start (the reason is on stderr). SDL stays initialised for the game. */
__attribute__((visibility("default"))) int sa_launcher_run(const sa_launcher_host *host, sa_launcher_result *result);

#ifdef __cplusplus
}
#endif

#endif
