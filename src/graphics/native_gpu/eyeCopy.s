// The headset picture's pass (Shadow::CopyEyes): each thread copies one texel of an eye texture into a plain 2D image,
// at an offset, so that two eyes end up side by side. The source is read through the descriptor the title gave the
// headset's reprojection: the texture unit follows its layer and its DCC. gfx1013, wave64, 8 x 8 threads a group.
//
// In: s[0:1] = two descriptors of 8 dwords each (the source, then the destination), s2 = the destination's x of the
// source's first column, s3 = the source's width (threads past it do nothing: they would write into the other eye),
// s4 and s5 = the group's x and y, v0 and v1 = the thread's x and y within its group.
//
// eyeCopyShader.inc is this file assembled: gen_display_copy.sh.
  s_load_dwordx8 s[8:15], s[0:1], 0
  s_load_dwordx8 s[16:23], s[0:1], 32
  s_lshl_b32 s4, s4, 3
  s_lshl_b32 s5, s5, 3
  v_add_nc_u32 v0, s4, v0
  v_add_nc_u32 v1, s5, v1
  v_cmp_gt_u32 vcc, s3, v0
  s_and_b64 exec, exec, vcc
  s_cbranch_execz done
  v_add_nc_u32 v6, s2, v0
  v_mov_b32_e32 v7, v1
  s_waitcnt lgkmcnt(0)
  image_load v[2:5], v[0:1], s[8:15] dmask:0xf dim:SQ_RSRC_IMG_2D unorm
  s_waitcnt vmcnt(0)
  image_store v[2:5], v[6:7], s[16:23] dmask:0xf dim:SQ_RSRC_IMG_2D unorm
done:
  s_endpgm
