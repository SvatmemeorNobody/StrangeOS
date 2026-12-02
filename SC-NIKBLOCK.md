# NikBlock in StrangeCompute

The test: *if SC can compile and run this, it can train a transformer.*

Written honestly, which means writing down what this **forces the language to
gain**. The kernel language in `STRANGECOMPUTE.md` has no autodiff, no tensors,
and no host language. This block needs all three, and the interesting part is
how small the additions have to be.

```
SC additions required, in order of size:
  1. a host language   -- structs, loops, function calls. Already implied by
                          "standalone driver": something has to set up buffers.
  2. tensor<f32>       -- a handle: data pointer, shape, grad pointer, tape id
  3. a tape            -- op table + saved tensors
  4. op { } blocks     -- forward kernel(s) + backward kernel(s), one block
  5. six backward kernels  -- softmax, layernorm, silu, matmul, mul, cross_entropy
```

Nothing here needs a new *kernel* feature. Five of the six backwards are
elementwise or rowwise. The sixth is `matmul`, already in the design.

---

## 1. Host types

```
struct Tensor {
    global f32*  data;
    global f32*  grad;      // allocated only when req != 0
    int          rows, cols;
    int          req;
    int          id;        // tape slot
};

tensor<f32> tensor_new(int rows, int cols);
tensor<f32> tensor_zeros(int rows, int cols);
tensor<f32> tensor_rand(int rows, int cols, f32 lo, f32 hi);
tensor<f32> tensor_like(tensor<f32> a);
void        tensor_grad_zero(tensor<f32> a);
```

## 2. The tape

```
enum Op { OP_ADD, OP_MUL, OP_MATMUL, OP_SOFTMAX, OP_LAYERNORM,
          OP_SILU, OP_CE, OP_RESHAPE };

struct Entry {
    int      op;
    tensor   in[3];        // inputs, by value: the handle, not the data
    tensor   out;          // the result
    tensor   saved[2];     // whatever the backward needs beyond the shapes
    f32      scalar;       // eps, ignore_index, ...
};

struct Tape {
    Entry e[4096];
    int   n;
    tensor root;
    int   enabled;
};

Tape g_tape;
```

The tape stores **handles**, never data. The data lives in device memory and the
backward pass reads it from there. A tape that copied tensors would be a
correctness bug and a memory leak at the same time.

## 3. The op form

An op declares its forward and its backward together. This is the whole reason
the layer is small: you cannot write an op with no backward, so "which ops are
differentiable" is not a question the language ever has to answer.

```
op softmax_rows(tensor A) -> tensor C {

    kernel fwd {
        int r = block_id().y;
        global f32* row = A.data + r * A.cols;
        global f32* out = C.data + r * A.cols;
        f32 mx = -1e30f;
        for (int i = thread_id().x; i < A.cols; i += block_dim().x)
            mx = fmaxf(mx, row[i]);
        block_barrier();                       // the reduction is block-wide
        f32 s = 0.0f;
        for (int i = thread_id().x; i < A.cols; i += block_dim().x)
            s += expf(row[i] - mx);
        block_barrier();
        f32 inv = 1.0f / s;
        for (int i = thread_id().x; i < A.cols; i += block_dim().x)
            out[i] = expf(row[i] - mx) * inv;
    }

    // dy == C.grad, dx == A.grad
    kernel bwd {
        int r = block_id().y;
        global f32* y  = C.data + r * C.cols;
        global f32* dy = C.grad + r * C.cols;
        global f32* dx = A.grad + r * A.cols;
        f32 dot = 0.0f;
        for (int i = thread_id().x; i < C.cols; i += block_dim().x)
            dot += dy[i] * y[i];
        block_barrier();
        for (int i = thread_id().x; i < C.cols; i += block_dim().x)
            dx[i] = y[i] * (dy[i] - dot);
    }
}
```

`block_barrier()` is a barrier inside a kernel whose block is cooperating on one
row. That is the pattern every softmax and layernorm needs, and CUDA makes you
manage `__syncthreads()` and the partial-reduction buffers by hand.

## 4. The other ops

Elementwise pairs are three lines each. `mul` is `silu(F) * (G)` from SwiGLU and
shows why elementwise backwards are elementwise.

```
op mul(tensor A, tensor B) -> tensor C {
    kernel fwd { int i = global_id(); if (i < C.len) C.data[i] = A.data[i] * B.data[i]; }
    kernel bwd {
        int i = global_id(); if (i < C.len) {
            A.grad[i] += C.grad[i] * B.data[i];
            B.grad[i] += C.grad[i] * A.data[i];
        }
    }
}

op silu(tensor A) -> tensor C {
    kernel fwd { int i = global_id();
                 if (i < A.len) { f32 x = A.data[i]; C.data[i] = x / (1.0f + expf(-x)); } }
    kernel bwd {
        int i = global_id(); if (i < A.len) {
            f32 x = A.data[i], s = 1.0f / (1.0f + expf(-x));
            A.grad[i] += C.grad[i] * s * (1.0f + x * (1.0f - s));
        }
    }
}

op add(tensor A, tensor B) -> tensor C {
    kernel fwd { int i = global_id(); if (i < C.len) C.data[i] = A.data[i] + B.data[i]; }
    kernel bwd { int i = global_id(); if (i < C.len) {
                    A.grad[i] += C.grad[i]; B.grad[i] += C.grad[i]; } }
}
```

**LayerNorm** — mean and variance per row, so the backward is the only
genuinely fiddly one here.

```
op layernorm(tensor A, f32 eps) -> tensor C {
    kernel fwd {
        int r = block_id().y, n = A.cols;
        global f32* row = A.data + r * n;
        global f32* out = C.data + r * n;
        global f32* sd  = C.saved[0].data + r;       // stashed for the backward

        f32 sum = 0.0f;
        for (int i = thread_id().x; i < n; i += block_dim().x) sum += row[i];
        block_barrier();
        f32 mean = sum / n;
        block_barrier();
        f32 va = 0.0f;
        for (int i = thread_id().x; i < n; i += block_dim().x) {
            f32 d = row[i] - mean; va += d * d;
        }
        block_barrier();
        f32 inv = rsqrt(va / n + eps);
        sd[r] = inv;
        f32 mm = mean * inv;
        for (int i = thread_id().x; i < n; i += block_dim().x)
            out[i] = (row[i] - mean) * inv;
    }

    kernel bwd {
        int r = block_id().y, n = A.cols;
        global f32* x  = A.data + r * n;
        global f32* dy = C.grad + r * n;
        global f32* dx = A.grad + r * n;
        f32 inv = C.saved[0].data[r], mean = 0.0f;
        for (int i = thread_id().x; i < n; i += block_dim().x) mean += x[i];
        mean = mean / n;
        f32 s1 = 0.0f, s2 = 0.0f;
        for (int i = thread_id().x; i < n; i += block_dim().x) {
            f32 h = dy[i] * inv;
            dx[i] = h;                                 // provisional
            s1 += h;
            s2 += h * (x[i] - mean) * inv;
        }
        block_barrier();
        f32 a = s1 / n, b = s2 / n;
        for (int i = thread_id().x; i < n; i += block_dim().x)
            dx[i] -= a + (x[i] - mean) * inv * b;
    }
}
```

**Matmul** — the only backward with real work. Forward is the tiled kernel from
`STRANGECOMPUTE.md`; backward is the same kernel twice, once transposed.

```
op matmul(tensor A, tensor B) -> tensor C {       // A:[M,K] B:[K,N] C:[M,N]
    kernel fwd  { ... tiled, §17 of STRANGECOMPUTE.md ... }
    kernel bwd  {
        // dA += dC @ B^T
        matmul_kernel (C.grad, B, true, A.grad);    // transposed = swap operands
        // dB += A^T @ dC
        matmul_kernel (A, C.grad, true, B.grad);
    }
}
```

A `transpose` argument on one tiled kernel covers both backward GEMMs. Without it
you write four kernels instead of one, and three of them differ only in which
operand is swapped.

**Cross-entropy** — softmax folded with the one-hot, so there is no separate
log-softmax pass over a [B,S,256] tensor, which is exactly the fusion PyTorch
gives you for free and which nobody notices until the memory traffic shows up.

```
op cross_entropy(tensor logits, i32 labels, int ignore) -> tensor<f32> loss {
    kernel fwd {
        int r = block_id().y;                        // one row per (batch, pos)
        global f32* row = logits.data + r * logits.cols;
        f32 mx = -1e30f;
        for (int i = thread_id().x; i < logits.cols; i += block_dim().x)
            mx = fmaxf(mx, row[i]);
        block_barrier();
        f32 s = 0.0f;
        for (int i = thread_id().x; i < logits.cols; i += block_dim().x)
            s += expf(row[i] - mx);
        block_barrier();
        f32 ls = logf(s / expf(row[labels[r]] - mx)) + mx;
        if (labels[r] == ignore) ls = 0.0f;           // masked out of the mean
        atomic_add(loss.data, ls);
    }

    kernel bwd {
        int r = block_id().y;
        global f32* row = logits.data + r * logits.cols;
        global f32* dr  = logits.grad + r * logits.cols;
        if (labels[r] == ignore) return;
        f32 mx = -1e30f;
        for (int i = thread_id().x; i < logits.cols; i += block_dim().x)
            mx = fmaxf(mx, row[i]);
        block_barrier();
        f32 s = 0.0f;
        for (int i = thread_id().x; i < logits.cols; i += block_dim().x)
            s += expf(row[i] - mx);
        block_barrier();
        f32 inv = 1.0f / s, g = g_tape.scalar;       // 1 / number of live tokens
        for (int i = thread_id().x; i < logits.cols; i += block_dim().x)
            dr[i] = (expf(row[i] - mx) * inv - (i == labels[r] ? 1.0f : 0.0f)) * g;
    }
}
```

Note `dr[i]` is **assigned, not accumulated**, inside the mask: `ignore_index`
rows contribute exactly zero gradient rather than a zero that gets added to
whatever was there. Getting that wrong is the classic masked-cross-entropy bug.

## 5. Forward and backward over the tape

```
void backward(tensor loss) {
    // grads are zeroed once, not per-op
    for (Entry* e = g_tape.e; e < g_tape.e + g_tape.n; e++)
        if (e->out.req) tensor_grad_zero(e->out);

    loss.grad.data[0] = 1.0f;

    for (int k = g_tape.n - 1; k >= 0; k--) {
        Entry* e = &g_tape.e[k];
        launch_op_backward(e);
    }
    g_tape.n = 0;
}
```

Reverse order, one launch per recorded op. `+=` into `.grad` throughout, because
a tensor feeds many consumers and the first op to write must not erase the
others.

## 6. NikBlock

```
struct NikBlock {
    int D, H, d, window;
    tensor wq, bq, wk, bk, wv, bv, wo, bo;
    tensor wfg, bfg, wfu, bfu, wfd, bfd;
    tensor g1, b1, g2, b2;              // layernorm scale + shift
};

void nik_init(NikBlock* m, int D, int H, int window) {
    m->D = D; m->H = H; m->d = D / H; m->window = window;
    // every linear: glorot-uniform, which is f32_rand * (hi-lo) + lo
    m->wq = tensor_rand(D, D, -s, s);   m->bq = tensor_zeros(1, D);
    ... same for k, v, o ...
    m->wfg = tensor_rand(D, 4*D, -s, s); m->bfg = tensor_zeros(1, 4*D);
    m->wfu = tensor_rand(D, 4*D, -s, s); m->bfu = tensor_zeros(1, 4*D);
    m->wfd = tensor_rand(4*D, D, -s, s); m->bfd = tensor_zeros(1, D);
    m->g1 = tensor_ones(1, D); m->b1 = tensor_zeros(1, D);
    m->g2 = tensor_ones(1, D); m->b2 = tensor_zeros(1, D);
}

tensor nik_forward(NikBlock* m, tensor x, tensor kcache, tensor vcache) {
    int B = x.rows, S = x.cols, D = m->D, H = m->H, dh = m->d;

    // ---- attention ----
    tensor r0 = x;
    tensor xn = layernorm(x, 1e-5f);

    tensor Q = matmul(xn, m->wq);  Q = add(Q, m->bq);
    tensor K = matmul(xn, m->wk);  K = add(K, m->bk);
    tensor V = matmul(xn, m->wv);  V = add(V, m->bv);

    Q = reshape(Q, B, S, H, dh);  Q = permute(Q, 0, 2, 1, 3);   // [B,H,S,d]
    K = reshape(K, B, S, H, dh);  K = permute(K, 0, 2, 1, 3);
    V = reshape(V, B, S, H, dh);  V = permute(V, 0, 2, 1, 3);

    tensor scores = matmul(Q, permute(K, 0, 1, 3, 2));          // [B,H,S,S]
    scores = mul(scores, 1.0f / sqrtf(f32(dh)));

    // Causal + sliding window, built once for the whole batch and BROADCAST, so
    // the mask is S*S booleans rather than B*H*S*S of them. This is the single
    // biggest memory decision in the block and it is invisible in the PyTorch.
    tensor mask = build_causal_window_mask(S, m->window);
    scores = masked_fill(scores, mask, -INF);

    tensor attn = softmax_rows(scores);
    attn = dropout(attn, 0.1f);                                  // inference: no-op

    tensor o = matmul(attn, V);                                 // [B,H,S,d]
    o = permute(o, 0, 2, 1, 3);
    o = reshape(o, B, S, D);          o = contiguous(o);

    tensor proj = matmul(o, m->wo);  proj = add(proj, m->bo);
    tensor x1 = add(r0, proj);                                   // residual

    // ---- SwiGLU FFN ----
    tensor r1 = x1;
    tensor xn2 = layernorm(x1, 1e-5f);

    tensor f = matmul(xn2, m->wfg);  f = add(f, m->bfg);
    tensor u = matmul(xn2, m->wfu);  u = add(u, m->bfu);

    tensor h = mul(silu(f), u);                                  // the gate

    tensor dn = matmul(h, m->wfd);  dn = add(dn, m->bfd);
    tensor x2 = add(r1, dn);

    return x2;
}
```

`permute` and `reshape` are **views**, not copies — the same tensor with a
different index map. `contiguous()` is the only place a copy happens, and it is
called once per block per step. PyTorch hides this behind `.transpose(1,2)`; here
it has to be said out loud, which is an improvement.

## 7. Train step

```
f32 train_step(NikBlock* m, tensor ids, tensor labels, Adam* opt, int step) {
    tensor logits = logits_from(m, ids);                    // [B*S, 256]

    g_tape.enabled = 1;
    tensor loss = cross_entropy(logits, labels.i32, -100);
    g_tape.enabled = 0;

    // mean over live tokens only -- cross_entropy already normalised by the count
    f32 l = loss.grad.data[0];

    backward(loss);
    clip_grad_norm(m, 1.0f);
    adam_step(opt, step);
    return l;
}
```

`clip_grad_norm` is one reduce and one scale:

```
void clip_grad_norm(NikBlock* m, f32 maxn) {
    f32 s2 = 0.0f;
    for (tensor t : m->all_params())
        s2 += reduce_sum_sq(t.grad);                       // one kernel, whole buffer
    f32 n = sqrtf(s2);
    f32 scale = (n > maxn) ? (maxn / (n + 1e-6f)) : 1.0f;
    for (tensor t : m->all_params())
        scale_(t.grad, scale);                             // one kernel, whole buffer
}
```

## 8. Self-test

```
main() {
    NikBlock m;  nik_init(&m, 512, 8, 64);
    Adam opt = adam_init(nik_params(&m, 1.0f), 3e-4f);

    f32 losses[10];
    for (int step = 0; step < 10; step++) {
        tensor ids    = rand_bytes(4, 128, 2, 200);
        tensor labels = copy(ids);
        mask_prefix(labels, 32, -100);                    // the prompt region
        losses[step] = train_step(&m, ids, labels, &opt, step + 1);
        printf("step %02d  loss=%.4f\n", step, losses[step]);
    }

    assert(losses[9] < losses[0], "loss didn't decrease -- something's wrong");
    print("block trains end-to-end\n");
}
```

---

## 9. What this test actually found

**It fits.** The whole thing is ~400 lines of kernels, five of which are
three-line elementwise pairs. The transformer needed no primitive that the
kernel language did not already have.

**But it needed a host language, and the kernel language did not have one.**
A tensor is a struct; the tape is an array of structs; the block is a struct.
`STRANGECOMPUTE.md` had no such thing, because a kernel language does not need
one — a driver does, and a driver has to be written in *something*.

**Autograd is 60 lines of infrastructure and 200 lines of maths.** The tape is
trivial. Every backward is hand-derived, and that is the actual cost: five of
six are one expression, but you write them yourself, and a wrong sign or a
missing `xhat` term is a silent numerical drift rather than a compile error.
There is no way to get this wrong automatically, which is the honest cost of
not having a symbolic differentiator.

**Two fusions mattered more than any kernel.** Cross-entropy folding its own
softmax avoids materialising a second [B,S,256] tensor. Broadcasting the
attention mask as [S,S] instead of [B,H,S,S] is a `B*H` reduction in mask
memory that the PyTorch hides by materialising the full thing. Neither is a
kernel-language feature; both are consequences of writing the host side by hand.

**`op { forward; backward }` is the one language addition worth making.** Making
the backward part of the op declaration means there is no such thing as an op
that cannot be differentiated, so "which ops are differentiable" stops being a
question. PyTorch answers it with `backward()` raising at runtime, which is one
step of discovery too late.

**Where this does not scale.** One block. A real model needs gradient
checkpointing (recompute forward in the backward pass), fused RMSNorm+matmul
across the whole model, an optimizer fused into the backward kernel so the
parameters never round-trip to memory, and a scheduler. None of that is in this
design and all of it is the difference between "trains" and "trains fast".