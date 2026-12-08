/* Native API for llama.cpp b12810 / ca123ba76. Single-threaded caller. */
#include "llm.h"
#include <llama.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>

struct llm {
    struct llama_model *model;
    struct llama_context *ctx;
    struct llama_sampler *sampler;
    struct llama_batch_ext *batch;
    const struct llama_vocab *vocab;
    bool (*abort_fn)(void *);
    void *opaque;
};

void llm_unload(struct llm *l)
{
    if (!l) return;
    if (l->batch) llama_batch_ext_free(l->batch);
    if (l->sampler) llama_sampler_free(l->sampler);
    if (l->ctx) llama_free(l->ctx);
    if (l->model) llama_model_free(l->model);
    llama_backend_free();
    free(l);
}

static bool load_progress(float progress, void *opaque)
{
    struct llm *l = opaque;
    (void)progress;
    return !l->abort_fn || !l->abort_fn(l->opaque);
}

struct llm *llm_load(const char *path, const char *backend_dir,
                     int threads, unsigned context, bool (*abort_fn)(void *), void *opaque)
{
    struct llm *l = calloc(1, sizeof *l);
    if (!l) return NULL;
    l->abort_fn = abort_fn;
    l->opaque = opaque;
    ggml_backend_load_all_from_path(backend_dir);
    llama_backend_init();
    struct llama_model_params mp = llama_model_default_params();
    static ggml_backend_dev_t cpu_only[] = { NULL };
    mp.devices = cpu_only;
    mp.n_gpu_layers = 0;
    mp.use_extra_bufts = false;
    mp.load_mode = LLAMA_LOAD_MODE_MMAP;
    mp.progress_callback = load_progress;
    mp.progress_callback_user_data = l;
    l->model = llama_model_load_from_file(path, mp);
    if (!l->model) goto fail;
    l->vocab = llama_model_get_vocab(l->model);
    if (!l->vocab) goto fail;
    struct llama_context_params cp = llama_context_default_params();
    cp.n_ctx = context;
    cp.n_batch = 128;
    cp.n_ubatch = 128;
    cp.n_seq_max = 1;
    cp.n_threads = threads;
    cp.n_threads_batch = threads;
    cp.offload_kqv = false;
    cp.op_offload = false;
    cp.abort_callback = abort_fn;
    cp.abort_callback_data = opaque;
    l->ctx = llama_init_from_model(l->model, cp);
    if (!l->ctx) goto fail;
    l->batch = llama_batch_ext_init(l->ctx);
    l->sampler = llama_sampler_init_greedy();
    if (!l->batch || !l->sampler) goto fail;
    return l;
fail:
    llm_unload(l);
    return NULL;
}

static int decode(struct llm *l, const llama_token *tokens, int n, int pos, bool logits)
{
    llama_batch_ext_clear(l->batch);
    for (int i = 0; i < n; ++i) {
        llama_pos p = pos + i;
        int idx = llama_batch_ext_add_token(l->batch, 0, tokens[i]);
        if (idx < 0 || !llama_batch_ext_set_pos(l->batch, idx, &p) ||
            !llama_batch_ext_set_output_logits(l->batch, idx, logits && i == n - 1))
            return -1;
    }
    return llama_process(l->ctx, LLAMA_PROCESS_TYPE_DECODE, l->batch) == 0 ? 0 : -1;
}

int llm_generate(struct llm *l, const char *prompt, unsigned max_tokens,
                 char *out, size_t cap)
{
    if (!l || !prompt || !out || !cap || !max_tokens || strlen(prompt) > INT32_MAX) return -1;
    out[0] = 0;
    int rc = -1;
    size_t used = 0;
    llama_token *tokens = NULL;
    llama_memory_clear(llama_get_memory(l->ctx), true);
    llama_sampler_reset(l->sampler);
    /* Dale's documented raw template: parse special tokens, do not add BOS. */
    int n = llama_tokenize(l->vocab, prompt, (int)strlen(prompt), NULL, 0, false, true);
    if (n >= 0 || n == INT32_MIN) goto done;
    n = -n;
    if ((unsigned)n >= llama_n_ctx(l->ctx) || max_tokens > llama_n_ctx(l->ctx) - (unsigned)n) {
        fprintf(stderr, "Prompt exceeds context capacity\n");
        rc = 1;
        goto done;
    }
    tokens = malloc((size_t)n * sizeof *tokens);
    if (!tokens) goto done;
    if (llama_tokenize(l->vocab, prompt, (int)strlen(prompt), tokens, n, false, true) != n) goto done;
    int step = (int)llama_n_batch(l->ctx);
    if (step <= 0) goto done;
    for (int pos = 0; pos < n;) {
        int count = n - pos < step ? n - pos : step;
        if (decode(l, tokens + pos, count, pos, pos + count == n)) goto done;
        pos += count;
    }
    for (unsigned i = 0; i < max_tokens; ++i) {
        if (l->abort_fn && l->abort_fn(l->opaque)) goto done;
        llama_token t = llama_sampler_sample(l->sampler, l->ctx, -1);
        if (t == LLAMA_TOKEN_NULL) goto done;
        if (llama_vocab_is_eog(l->vocab, t)) { rc = used ? 0 : 1; goto done; }
        /* Preserve special-token text so JSON validation rejects it. */
        char piece[4096];
        int k = llama_token_to_piece(l->vocab, t, piece, sizeof piece, 0, true);
        if (k < 0 || (size_t)k >= cap - used || memchr(piece, 0, (size_t)k)) goto done;
        memcpy(out + used, piece, (size_t)k);
        used += (size_t)k;
        out[used] = 0;
        if (i + 1 < max_tokens && decode(l, &t, 1, n + (int)i, true)) goto done;
    }
    /* Reject replies that hit the token limit without EOG. */
    rc = 1;
done:
    free(tokens);
    llama_memory_clear(llama_get_memory(l->ctx), true);
    llama_sampler_reset(l->sampler);
    if (rc) out[0] = 0;
    return rc;
}
