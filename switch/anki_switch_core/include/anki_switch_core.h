/* C interface to Anki's Rust backend (anki_switch_core, Nintendo Switch).
 *
 * The AnkiNX app talks to the backend through one JSON command API
 * (anki_switch_core/src/api.rs).
 */
#ifndef ANKI_SWITCH_CORE_H
#define ANKI_SWITCH_CORE_H

#ifdef __cplusplus
extern "C" {
#endif

/* args: JSON object or NULL. Returns {"ok": ...} or {"error": "...", "kind": "..."}
 * as a NUL-terminated string; free it with ankinx_free. Blocking: call from a
 * worker thread for anything that touches the network. */
char *ankinx_call(const char *cmd, const char *args);
void ankinx_free(char *json);

/* NUL-terminated build hash of the bundled Anki backend; owned by the library. */
const char *anki_buildhash(void);

#ifdef __cplusplus
}
#endif

#endif /* ANKI_SWITCH_CORE_H */
