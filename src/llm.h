#ifndef GOGO_LLM_H
#define GOGO_LLM_H
#include <stddef.h>
#include <stdbool.h>
struct llm;
struct llm *llm_load(const char *model_path, const char *backend_dir,
                     int threads, unsigned context, bool (*abort_fn)(void *), void *opaque);
int llm_generate(struct llm *l, const char *prompt, unsigned max_tokens,
                 char *out, size_t out_size);
void llm_unload(struct llm *l);
#endif
