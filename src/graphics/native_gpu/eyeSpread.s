// The headset picture's pass for a foveated eye texture (Shadow::CopyEyes): each thread writes one pixel of the picture
// and takes it, filtered, from where the title drew it. gfx1013, wave64, 8 x 8 threads a group.
//
// In: s[0:1] = the source's descriptor (8 dwords), the destination's (8), a sampler (4) and the address of the table: a
// float per column, then a float per row, the normalized texture coordinates. s2 = the destination's x of the picture's
// first column, s3 = the picture's width, s4 and s5 = the group's x and y, v0 and v1 = the thread's x and y.
//
// eyeSpreadShader.inc is this file assembled: gen_display_copy.sh.
  s_load_dwordx8 s[8:15], s[0:1], 0
  s_load_dwordx8 s[16:23], s[0:1], 32
  s_load_dwordx4 s[24:27], s[0:1], 64
  s_load_dwordx2 s[28:29], s[0:1], 80
  s_lshl_b32 s4, s4, 3
  s_lshl_b32 s5, s5, 3
  v_add_nc_u32 v0, s4, v0
  v_add_nc_u32 v1, s5, v1
  v_cmp_gt_u32 vcc, s3, v0
  s_and_b64 exec, exec, vcc
  s_cbranch_execz done
  v_add_nc_u32 v6, s2, v0
  v_mov_b32_e32 v7, v1
  v_add_nc_u32 v1, s3, v1
  v_lshlrev_b32 v0, 2, v0
  v_lshlrev_b32 v1, 2, v1
  s_waitcnt lgkmcnt(0)
  global_load_dword v2, v0, s[28:29]
  global_load_dword v3, v1, s[28:29]
  s_waitcnt vmcnt(0)
  image_sample_lz v[2:5], v[2:3], s[8:15], s[24:27] dmask:0xf dim:SQ_RSRC_IMG_2D
  s_waitcnt vmcnt(0)
  image_store v[2:5], v[6:7], s[16:23] dmask:0xf dim:SQ_RSRC_IMG_2D unorm
done:
  s_endpgm
