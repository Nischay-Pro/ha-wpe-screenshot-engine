#include "jpeg_dest.h"

#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Keep in sync with encode_jpeg() and MAX_OUTPUT_IMAGE_BYTES in main.c. */
#define ENGINE_INITIAL_CAPACITY (64u * 1024u)
#define ENGINE_LIMIT (20u * 1024u * 1024u)

typedef struct {
    struct jpeg_error_mgr base;
    jmp_buf jump;
} TestErrorManager;

typedef struct {
    struct jpeg_compress_struct compressor;
    TestErrorManager error;
    JpegBoundedDestination destination;
    gboolean created;
} TestEncoder;

static void
test_error_exit(j_common_ptr compressor)
{
    TestErrorManager *error = (TestErrorManager *) compressor->err;
    longjmp(error->jump, 1);
}

/*
 * Noise over a gradient: compresses poorly, so small images still grow the
 * destination several times, and the Huffman encoder crosses each buffer end
 * in the middle of an MCU.
 */
static guint8 *
make_image(guint width, guint height, guint32 seed)
{
    guint8 *rgb = g_malloc((gsize) width * height * 3u);
    guint32 state = seed;
    for (gsize i = 0; i < (gsize) width * height; ++i) {
        state = state * UINT32_C(1664525) + UINT32_C(1013904223);
        guint x = (guint) (i % width);
        guint y = (guint) (i / width);
        rgb[i * 3u] = (guint8) (((x * 255u) / MAX(width, 1u)) ^ (state >> 24));
        rgb[i * 3u + 1u] =
            (guint8) (((y * 255u) / MAX(height, 1u)) ^ (state >> 16));
        rgb[i * 3u + 2u] = (guint8) (state >> 8);
    }
    return rgb;
}

/* Same settings as encode_jpeg() in main.c. */
static void
compress_image(j_compress_ptr compressor, const guint8 *rgb, guint width,
               guint height)
{
    compressor->image_width = width;
    compressor->image_height = height;
    compressor->input_components = 3;
    compressor->in_color_space = JCS_RGB;
    jpeg_set_defaults(compressor);
    jpeg_set_quality(compressor, 85, TRUE);
    jpeg_start_compress(compressor, TRUE);
    while (compressor->next_scanline < compressor->image_height) {
        JSAMPROW row = (JSAMPROW) (rgb + (gsize) compressor->next_scanline *
                                   width * 3u);
        jpeg_write_scanlines(compressor, &row, 1);
    }
    jpeg_finish_compress(compressor);
}

static guint8 *
encode_reference(const guint8 *rgb, guint width, guint height, size_t *length)
{
    struct jpeg_compress_struct compressor;
    struct jpeg_error_mgr error;
    unsigned char *output = NULL;
    unsigned long output_length = 0;
    compressor.err = jpeg_std_error(&error);
    jpeg_create_compress(&compressor);
    jpeg_mem_dest(&compressor, &output, &output_length);
    compress_image(&compressor, rgb, width, height);
    jpeg_destroy_compress(&compressor);
    *length = output_length;
    return output;
}

/* Returns NULL and sets *overflow when the encoder exits with an error. */
static guint8 *
encode_bounded(const guint8 *rgb, guint width, guint height,
               size_t initial_capacity, size_t limit, size_t *length,
               gboolean *overflow)
{
    TestEncoder *encoder = g_new0(TestEncoder, 1);
    encoder->destination.buffer = g_malloc(initial_capacity);
    encoder->destination.capacity = initial_capacity;
    encoder->destination.limit = limit;
    encoder->compressor.err = jpeg_std_error(&encoder->error.base);
    encoder->error.base.error_exit = test_error_exit;
    if (setjmp(encoder->error.jump)) {
        *overflow = encoder->destination.overflow;
        if (encoder->created)
            jpeg_destroy_compress(&encoder->compressor);
        g_free(encoder->destination.buffer);
        g_free(encoder);
        return NULL;
    }
    jpeg_create_compress(&encoder->compressor);
    encoder->created = TRUE;
    wpe_jpeg_destination_attach(&encoder->compressor, &encoder->destination);
    compress_image(&encoder->compressor, rgb, width, height);
    jpeg_destroy_compress(&encoder->compressor);
    guint8 *output = encoder->destination.buffer;
    *length = encoder->destination.output_length;
    *overflow = encoder->destination.overflow;
    g_free(encoder);
    return output;
}

/*
 * The bounded destination must produce the same bytes as jpeg_mem_dest().
 * min_growths guards the premise: the reference output must be large
 * enough to grow the buffer at least that many times (0 = fits without
 * growing).
 */
static gboolean
check_matches_reference(guint width, guint height, size_t initial_capacity,
                        guint min_growths)
{
    guint8 *rgb = make_image(width, height, width * 31u + height);
    size_t reference_length = 0;
    guint8 *reference = encode_reference(rgb, width, height,
                                         &reference_length);
    size_t threshold = initial_capacity;
    for (guint i = 1u; i < min_growths; ++i)
        threshold *= 2u;
    gboolean premise = min_growths ? reference_length > threshold
                                   : reference_length <= initial_capacity;
    if (!premise) {
        fprintf(stderr,
                "%ux%u: reference is %zu bytes, cannot cover %u growth(s) "
                "from %zu bytes\n",
                width, height, reference_length, min_growths,
                initial_capacity);
        free(reference);
        g_free(rgb);
        return FALSE;
    }

    size_t length = 0;
    gboolean overflow = FALSE;
    guint8 *output = encode_bounded(rgb, width, height, initial_capacity,
                                    ENGINE_LIMIT, &length, &overflow);
    gboolean ok = output && !overflow && length == reference_length &&
                  memcmp(output, reference, length) == 0;
    if (!ok) {
        size_t common = output ? MIN(length, reference_length) : 0;
        size_t offset = 0;
        while (offset < common && output[offset] == reference[offset])
            ++offset;
        fprintf(stderr,
                "%ux%u from %zu bytes: got %zu bytes, reference %zu bytes, "
                "first difference at offset %zu\n",
                width, height, initial_capacity, length, reference_length,
                offset);
    }
    g_free(output);
    free(reference);
    g_free(rgb);
    return ok;
}

static gboolean
check_limit_overflow(void)
{
    guint8 *rgb = make_image(256u, 256u, 7u);
    size_t length = 0;
    gboolean overflow = FALSE;
    guint8 *output = encode_bounded(rgb, 256u, 256u, 1024u, 4096u, &length,
                                    &overflow);
    g_free(rgb);
    if (output || !overflow) {
        fprintf(stderr, "limit overflow: expected an error with overflow set\n");
        g_free(output);
        return FALSE;
    }
    return TRUE;
}

int
main(void)
{
    /* Fits the engine's initial buffer: no growth. */
    if (!check_matches_reference(64u, 64u, ENGINE_INITIAL_CAPACITY, 0u))
        return 1;
    /* Grows the engine's 64 KiB buffer at least twice. */
    if (!check_matches_reference(640u, 480u, ENGINE_INITIAL_CAPACITY, 2u))
        return 1;
    /* Many growths from a small buffer, odd sizes. */
    if (!check_matches_reference(333u, 211u, 1024u, 6u))
        return 1;
    if (!check_matches_reference(1u, 4097u, 512u, 3u))
        return 1;
    if (!check_limit_overflow())
        return 1;
    puts("JPEG destination tests passed");
    return 0;
}
