/* The profile, implemented: defaults compiled in, the file over what it sets,
 * the environment over the key. */

#include "infra/config.h"
#include "infra/json.h"
#include "infra/platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

loom_llm_config g_llm = {
    .base_url = "https://maas.hikvision.com.cn/v1",
    .model = "DeepSeek-V4-Flash-0731",
    .api_key_env = "MAAS_API_KEY",
    .extra_system = "Answer in two short paragraphs and cite the links you used.",
    .temperature = 0.7f,
    .max_tokens = 1024,
    .context_window = 128000,
    .stream = true,
};

void loom_config_dir(char *out, int cap) {
#ifdef _WIN32
    const char *base = getenv("APPDATA");
    snprintf(out, (size_t)cap, "%s\\Loom", base && base[0] ? base : ".");
#else
    const char *home = getenv("HOME");
    snprintf(out, (size_t)cap, "%s/.config/loom", home && home[0] ? home : ".");
#endif
}

static void loom_llm_config_path(char *out, int cap) {
    char dir[512];
    loom_config_dir(dir, sizeof dir);
#ifdef _WIN32
    snprintf(out, (size_t)cap, "%s\\llm.json", dir);
#else
    snprintf(out, (size_t)cap, "%s/llm.json", dir);
#endif
}

static void loom_make_dir(const char *dir) {
#ifdef _WIN32
    CreateDirectoryA(dir, NULL);
#else
    mkdir(dir, 0755);
#endif
}

void loom_llm_config_load(void) {
    char path[512];
    loom_llm_config_path(path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    static char buf[8192];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    const char *v;
    if ((v = loom_j_field(buf, "base_url"))) loom_j_string(v, g_llm.base_url, sizeof g_llm.base_url);
    if ((v = loom_j_field(buf, "model"))) loom_j_string(v, g_llm.model, sizeof g_llm.model);
    if ((v = loom_j_field(buf, "api_key"))) loom_j_string(v, g_llm.api_key, sizeof g_llm.api_key);
    if ((v = loom_j_field(buf, "api_key_env"))) loom_j_string(v, g_llm.api_key_env, sizeof g_llm.api_key_env);
    if ((v = loom_j_field(buf, "extra_system"))) loom_j_string(v, g_llm.extra_system, sizeof g_llm.extra_system);
    if ((v = loom_j_field(buf, "temperature"))) g_llm.temperature = (float)atof(v);
    if ((v = loom_j_field(buf, "max_tokens"))) g_llm.max_tokens = atoi(v);
    if ((v = loom_j_field(buf, "context_window"))) g_llm.context_window = atoi(v);
    if ((v = loom_j_field(buf, "stream"))) g_llm.stream = strncmp(v, "true", 4) == 0;
}

void loom_llm_config_save(void) {
    char dir[512], path[512], text[4096];
    loom_config_dir(dir, sizeof dir);
    loom_make_dir(dir);
    loom_llm_config_path(path, sizeof path);
    loom_sb b = { text, 0, (int)sizeof text };
    loom_sb_puts(&b, "{\n  \"base_url\": ");
    loom_sb_json(&b, g_llm.base_url);
    loom_sb_puts(&b, ",\n  \"model\": ");
    loom_sb_json(&b, g_llm.model);
    loom_sb_puts(&b, ",\n  \"api_key\": ");
    loom_sb_json(&b, g_llm.api_key);
    loom_sb_puts(&b, ",\n  \"api_key_env\": ");
    loom_sb_json(&b, g_llm.api_key_env);
    loom_sb_puts(&b, ",\n  \"extra_system\": ");
    loom_sb_json(&b, g_llm.extra_system);
    loom_sb_printf(&b, ",\n  \"temperature\": %.2f", (double)g_llm.temperature);
    loom_sb_printf(&b, ",\n  \"max_tokens\": %d", g_llm.max_tokens);
    loom_sb_printf(&b, ",\n  \"context_window\": %d", g_llm.context_window);
    loom_sb_printf(&b, ",\n  \"stream\": %s\n}\n", g_llm.stream ? "true" : "false");
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(text, 1, (size_t)(b.len < b.cap ? b.len : b.cap - 1), f);
    fclose(f);
}

/* The key in force: what the file holds, else the environment variable. */
const char *loom_llm_key(void) {
    if (g_llm.api_key[0]) return g_llm.api_key;
    if (g_llm.api_key_env[0]) {
        const char *v = getenv(g_llm.api_key_env);
        if (v && v[0]) return v;
    }
    return "";
}
