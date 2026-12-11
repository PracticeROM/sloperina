/* zstd_decompress.c (zstd's educational decoder) with a frame's blocks reachable one at a time, for
 * game/zstd.cpp's stream (a frame too big to hold, decoded a block at a time). Built in its place:
 * the decoder's own functions are static to it. */
#include "zstd_decompress.c"

size_t zstd_glue_ctx_size(void) { return sizeof(frame_context_t); }

/* the magic number and the frame header from in[0, len) into ctx (no dictionary): the bytes they
 * take; the header's window, content size (0: not said) and dictionary ID */
size_t zstd_glue_begin(void *ctx, const u8 *in, size_t len, size_t *window, size_t *content, u32 *dict_id)
{
  istream_t is = IO_make_istream(in, len);
  if ((u32)IO_read_bits(&is, 32) != ZSTD_MAGIC_NUMBER)
    ERROR("not a zstd frame"); /* not menu text */
  init_frame_context((frame_context_t *)ctx, &is, NULL);
  const frame_header_t *h = &((frame_context_t *)ctx)->header;
  *window = h->window_size;
  *content = h->frame_content_size;
  *dict_id = h->dictionary_id;
  return (size_t)(is.ptr - in);
}

/* one compressed block's src[0, len) decoded to dst (cap bytes, after the frame's earlier output):
 * the bytes it made */
size_t zstd_glue_block(void *ctx, u8 *dst, size_t cap, const u8 *src, size_t len)
{
  istream_t in = IO_make_istream(src, len);
  ostream_t out = IO_make_ostream(dst, cap);
  decompress_block((frame_context_t *)ctx, &out, &in);
  return (size_t)(out.ptr - dst);
}

/* a raw or RLE block's n bytes, put out by the caller */
void zstd_glue_add_output(void *ctx, size_t n) { ((frame_context_t *)ctx)->current_total_output += n; }
