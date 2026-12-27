/* spotifycore.h -- the C interface of spotifycore.dll (librespot for
 * Windows 10 Mobile). See core/src/lib.rs for the full contract.
 *
 * Strings are NUL-terminated UTF-8. Calls that touch the network return at
 * once; their results arrive through the event callback, on a thread of the
 * core's own, never the caller's. */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* kind: "auth", "session", "track", "state", "position", "volume", "modes",
 *       "queue", "controller", "unavailable", "view", "api".
 * id:   the request id for "view" and "api", otherwise 0.
 * json: the payload, a JSON object. Valid only during the call. */
typedef void (*sc_event_fn)(void* user, const char* kind, uint32_t id,
                            const char* json);

/* 0 = started, 1 = already running, negative = failed (see the log). */
int32_t sc_init(const char* data_dir, const char* settings_json,
                sc_event_fn on_event, void* user);
void sc_update_settings(const char* settings_json);
void sc_free(char* s);
void sc_flush_log(void);

/* Signing in. */
int32_t sc_has_stored_credentials(void);
int32_t sc_login_stored(void);
char* sc_oauth_begin(void); /* the URL to open; free with sc_free */
int32_t sc_oauth_is_redirect(const char* url);
void sc_oauth_finish(const char* redirect_url);
void sc_device_auth_begin(void);
void sc_login_cancel(void);
void sc_logout(void);

/* Playback. */
int32_t sc_play(const char* request_json);
int32_t sc_command(const char* cmd, int64_t arg);
int32_t sc_add_to_queue(const char* uri);

/* Audio: 44100 Hz, stereo, signed 16-bit, interleaved. */
void sc_audio_format(uint32_t* sample_rate, uint32_t* channels, uint32_t* bits);
uint32_t sc_audio_read(int16_t* dst, uint32_t samples, uint32_t timeout_ms);
int32_t sc_audio_active(void);
uint32_t sc_audio_queued(void);

/* Data. */
void sc_view(uint32_t request_id, const char* kind, const char* arg);
/* set: "collection" (tracks, albums) or "artist"; answers with an "api"
 * event carrying {"status": 200} or an "error". */
void sc_library_write(uint32_t request_id, const char* set, const char* uri,
                      int32_t remove);
void sc_api_get(uint32_t request_id, const char* path);

#ifdef __cplusplus
}
#endif
