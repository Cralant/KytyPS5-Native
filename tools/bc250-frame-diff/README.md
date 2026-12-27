# bc250-frame-diff

`frame_diff.py` reads the display surfaces and render targets that Kyty saves at chosen flips
(`KYTY_NATIVE_GPU_DUMP_FLIPS=300-3000/50 KYTY_NATIVE_GPU_DUMP_DIR=...`, or "dump N" on the control
socket): it undoes the tiling of `flip_<n>.native.raw` by the layout in `flip_<n>.txt`.
`tools/bc250-runs/previews.py` makes small pictures with it.

Its comparison with `flip_<n>.vulkan.raw` is for dumps of builds up to December 2026: Kyty's Vulkan
renderer, which drew the same command buffers a second time, is gone.

Supported surfaces: 32 bpp, linear or SW_64KB_R_X (render target). A dumped flip takes about 66 MB.
