# GPU profile after optimisation (2026-11-14, merged master fc01b0b)

RTX 5080 Laptop, driver 595.79, bridge (zero-copy) path, all effects. Baseline numbers: PROFILE_BASELINE.md (UHD all + production 91.5 ms, HD 21.7 ms, HD synthesis 3442 ms).

### 3840x2160, all effects + grain production, bridge (renderDevice) path

Median of 10 runs after 3 warm-up. GPU frame (first -> last timestamp): **28.44 ms** (min 27.86, max 33.01). Bridge wall clock: copy-in 0.30, Vulkan submit->fence 29.00, copy-out 0.97, total 30.30 ms.

Renderer buffers held (transientCachedBytes): 2372 MB, plus the bridge interop (2 exported float buffers, GL textures).

| Effect group | GPU ms | % of frame |
|---|---:|---:|
| core (exposure + develop) | 0.80 | 2.8 |
| print/scan | 3.29 | 11.6 |
| halation | 2.96 | 10.4 |
| camera diffusion | 6.12 | 21.5 |
| print diffusion | 6.12 | 21.5 |
| DIR couplers | 4.52 | 15.9 |
| scanner post | 1.29 | 4.6 |
| grain | 1.85 | 6.5 |
| I/O copies | 0.91 | 3.2 |
| (sum of group medians) | 27.87 | 98.0 |

| # | Pass | What | calls | GPU ms | % of frame |
|---:|---|---|---:|---:|---:|
| 1 | `dir/op7/c0` | fast_blur_x | 1 | 1.979 | 7.0 |
| 2 | `dir/op8/c0` | fast_blur_y | 1 | 1.949 | 6.9 |
| 3 | `print_scan/op1` | print_raw | 1 | 1.675 | 5.9 |
| 4 | `print_scan/op2` | final_from_print_raw | 1 | 1.541 | 5.4 |
| 5 | `print_diffusion/op16/c5` | fast_blur_y | 1 | 1.414 | 5.0 |
| 6 | `camera_diffusion/op16/c5` | fast_blur_y | 1 | 1.380 | 4.9 |
| 7 | `scanner_post/op9` | fused | 1 | 1.294 | 4.6 |
| 8 | `halation/op12` | fused_bounce_y | 1 | 1.254 | 4.4 |
| 9 | `halation/op10` | fused_scatter | 1 | 1.121 | 3.9 |
| 10 | `grain/op14` | production_fused | 1 | 1.005 | 3.5 |
| 11 | `print_diffusion/op16/c4` | fast_blur_y | 1 | 0.989 | 3.5 |
| 12 | `camera_diffusion/op16/c4` | fast_blur_y | 1 | 0.985 | 3.5 |
| | (30 more passes) | | | 11.059 | 38.9 |

### 1920x1080, all effects + grain production, bridge (renderDevice) path

Median of 10 runs after 3 warm-up. GPU frame (first -> last timestamp): **7.19 ms** (min 6.93, max 7.46). Bridge wall clock: copy-in 0.08, Vulkan submit->fence 7.53, copy-out 0.33, total 7.94 ms.

Renderer buffers held (transientCachedBytes): 593 MB, plus the bridge interop (2 exported float buffers, GL textures).

| Effect group | GPU ms | % of frame |
|---|---:|---:|
| core (exposure + develop) | 0.20 | 2.7 |
| print/scan | 0.89 | 12.4 |
| halation | 0.66 | 9.2 |
| camera diffusion | 1.90 | 26.3 |
| print diffusion | 1.87 | 26.0 |
| DIR couplers | 0.74 | 10.2 |
| scanner post | 0.30 | 4.1 |
| grain | 0.44 | 6.1 |
| I/O copies | 0.18 | 2.5 |
| (sum of group medians) | 7.16 | 99.6 |

| # | Pass | What | calls | GPU ms | % of frame |
|---:|---|---|---:|---:|---:|
| 1 | `print_scan/op1` | print_raw | 1 | 0.431 | 6.0 |
| 2 | `print_scan/op2` | final_from_print_raw | 1 | 0.402 | 5.6 |
| 3 | `dir/op8/c0` | fast_blur_y | 1 | 0.336 | 4.7 |
| 4 | `print_diffusion/op16/c5` | fast_blur_y | 1 | 0.317 | 4.4 |
| 5 | `halation/op12` | fused_bounce_y | 1 | 0.308 | 4.3 |
| 6 | `dir/op7/c0` | fast_blur_x | 1 | 0.304 | 4.2 |
| 7 | `camera_diffusion/op16/c5` | fast_blur_y | 1 | 0.299 | 4.2 |
| 8 | `scanner_post/op9` | fused | 1 | 0.296 | 4.1 |
| 9 | `grain/op14` | production_fused | 1 | 0.255 | 3.5 |
| 10 | `camera_diffusion/op16/c4` | fast_blur_y | 1 | 0.253 | 3.5 |
| 11 | `print_diffusion/op16/c6` | fast_blur_y | 1 | 0.252 | 3.5 |
| 12 | `print_diffusion/op16/c4` | fast_blur_y | 1 | 0.250 | 3.5 |
| | (34 more passes) | | | 3.449 | 47.9 |

### 3840x2160, all effects + grain preview, bridge (renderDevice) path

Median of 10 runs after 3 warm-up. GPU frame (first -> last timestamp): **28.18 ms** (min 26.99, max 28.82). Bridge wall clock: copy-in 0.29, Vulkan submit->fence 28.59, copy-out 0.94, total 30.01 ms.

Renderer buffers held (transientCachedBytes): 2372 MB, plus the bridge interop (2 exported float buffers, GL textures).

| Effect group | GPU ms | % of frame |
|---|---:|---:|
| core (exposure + develop) | 0.79 | 2.8 |
| print/scan | 3.43 | 12.2 |
| halation | 3.22 | 11.4 |
| camera diffusion | 6.51 | 23.1 |
| print diffusion | 6.60 | 23.4 |
| DIR couplers | 4.61 | 16.4 |
| scanner post | 1.33 | 4.7 |
| grain | 0.62 | 2.2 |
| I/O copies | 0.85 | 3.0 |
| (sum of group medians) | 27.97 | 99.2 |

| # | Pass | What | calls | GPU ms | % of frame |
|---:|---|---|---:|---:|---:|
| 1 | `dir/op8/c0` | fast_blur_y | 1 | 2.061 | 7.3 |
| 2 | `dir/op7/c0` | fast_blur_x | 1 | 1.961 | 7.0 |
| 3 | `print_scan/op1` | print_raw | 1 | 1.675 | 5.9 |
| 4 | `print_scan/op2` | final_from_print_raw | 1 | 1.565 | 5.6 |
| 5 | `print_diffusion/op16/c5` | fast_blur_y | 1 | 1.410 | 5.0 |
| 6 | `camera_diffusion/op16/c5` | fast_blur_y | 1 | 1.362 | 4.8 |
| 7 | `scanner_post/op9` | fused | 1 | 1.329 | 4.7 |
| 8 | `halation/op12` | fused_bounce_y | 1 | 1.248 | 4.4 |
| 9 | `halation/op10` | fused_scatter | 1 | 1.124 | 4.0 |
| 10 | `print_diffusion/op16/c4` | fast_blur_y | 1 | 0.990 | 3.5 |
| 11 | `camera_diffusion/op16/c4` | fast_blur_y | 1 | 0.980 | 3.5 |
| 12 | `print_diffusion/op15/c4` | fast_blur_x | 1 | 0.748 | 2.7 |
| | (29 more passes) | | | 10.005 | 35.5 |

### 1920x1080, all effects + grain preview, bridge (renderDevice) path

Median of 10 runs after 3 warm-up. GPU frame (first -> last timestamp): **7.23 ms** (min 6.80, max 7.64). Bridge wall clock: copy-in 0.10, Vulkan submit->fence 7.59, copy-out 0.34, total 8.04 ms.

Renderer buffers held (transientCachedBytes): 593 MB, plus the bridge interop (2 exported float buffers, GL textures).

| Effect group | GPU ms | % of frame |
|---|---:|---:|
| core (exposure + develop) | 0.20 | 2.7 |
| print/scan | 0.89 | 12.3 |
| halation | 0.66 | 9.1 |
| camera diffusion | 2.09 | 28.9 |
| print diffusion | 1.89 | 26.2 |
| DIR couplers | 0.74 | 10.2 |
| scanner post | 0.30 | 4.1 |
| grain | 0.16 | 2.3 |
| I/O copies | 0.18 | 2.5 |
| (sum of group medians) | 7.10 | 98.2 |

| # | Pass | What | calls | GPU ms | % of frame |
|---:|---|---|---:|---:|---:|
| 1 | `print_scan/op1` | print_raw | 1 | 0.429 | 5.9 |
| 2 | `print_scan/op2` | final_from_print_raw | 1 | 0.407 | 5.6 |
| 3 | `dir/op8/c0` | fast_blur_y | 1 | 0.336 | 4.6 |
| 4 | `print_diffusion/op16/c5` | fast_blur_y | 1 | 0.317 | 4.4 |
| 5 | `halation/op12` | fused_bounce_y | 1 | 0.308 | 4.3 |
| 6 | `dir/op7/c0` | fast_blur_x | 1 | 0.304 | 4.2 |
| 7 | `camera_diffusion/op16/c5` | fast_blur_y | 1 | 0.301 | 4.2 |
| 8 | `scanner_post/op9` | fused | 1 | 0.297 | 4.1 |
| 9 | `camera_diffusion/op16/c4` | fast_blur_y | 1 | 0.255 | 3.5 |
| 10 | `print_diffusion/op16/c6` | fast_blur_y | 1 | 0.253 | 3.5 |
| 11 | `print_diffusion/op16/c4` | fast_blur_y | 1 | 0.250 | 3.5 |
| 12 | `camera_diffusion/op16/c6` | fast_blur_y | 1 | 0.246 | 3.4 |
| | (33 more passes) | | | 3.195 | 44.2 |

### 1920x1080, all effects + grain synthesis, bridge (renderDevice) path

Median of 3 runs after 1 warm-up. GPU frame (first -> last timestamp): **280.90 ms** (min 254.74, max 283.16). Bridge wall clock: copy-in 0.10, Vulkan submit->fence 281.27, copy-out 0.36, total 281.78 ms.

Renderer buffers held (transientCachedBytes): 593 MB, plus the bridge interop (2 exported float buffers, GL textures).

| Effect group | GPU ms | % of frame |
|---|---:|---:|
| core (exposure + develop) | 0.18 | 0.1 |
| print/scan | 0.86 | 0.3 |
| halation | 0.64 | 0.2 |
| camera diffusion | 1.86 | 0.7 |
| print diffusion | 1.85 | 0.7 |
| DIR couplers | 0.71 | 0.3 |
| scanner post | 0.28 | 0.1 |
| grain | 274.11 | 97.6 |
| I/O copies | 0.17 | 0.1 |
| (sum of group medians) | 280.66 | 99.9 |

| # | Pass | What | calls | GPU ms | % of frame |
|---:|---|---|---:|---:|---:|
| 1 | `grain/op17` | synthesis_layers_fast | 18 | 273.367 | 97.3 |
| 2 | `print_scan/op1` | print_raw | 1 | 0.413 | 0.1 |
| 3 | `print_scan/op2` | final_from_print_raw | 1 | 0.395 | 0.1 |
| 4 | `dir/op8/c0` | fast_blur_y | 1 | 0.330 | 0.1 |
| 5 | `print_diffusion/op16/c5` | fast_blur_y | 1 | 0.313 | 0.1 |
| | (42 more passes) | | | 5.509 | 2.0 |

