/* llm-config: where the model is, and the key that reaches it.
 *
 * The shape DeepSeek Harness calls a config schema: every field has a default
 * compiled in, the file overrides what it sets, and the environment covers the
 * key so it need not sit on disk at all. */
#ifndef LOOM_CONFIG_H
#define LOOM_CONFIG_H

#include <stdbool.h>

typedef struct loom_llm_config {
    char base_url[192];
    char model[96];
    char api_key[256];
    char api_key_env[48];
    char extra_system[512];
    float temperature;
    int max_tokens;
    int context_window;
    bool stream;
} loom_llm_config;

/* The config in force, with the defaults above baked in. */
extern loom_llm_config g_llm;

/* %APPDATA%\Loom on Windows, $HOME/.config/loom elsewhere. */
void loom_config_dir(char *out, int cap);

void loom_llm_config_load(void);
void loom_llm_config_save(void);

/* The key in force: what the file holds, else the environment variable. */
const char *loom_llm_key(void);

#endif /* LOOM_CONFIG_H */
