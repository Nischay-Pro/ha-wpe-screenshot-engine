#ifndef WPE_JPEG_DEST_H
#define WPE_JPEG_DEST_H

#include <glib.h>
#include <stddef.h>
#include <stdio.h>

#include <jpeglib.h>

/*
 * Growable in-memory libjpeg destination with an upper bound. The caller
 * zero-initializes the struct (overflow is never reset), then sets buffer
 * (allocated with GLib, capacity bytes, capacity > 0) and limit before
 * attaching. base must stay the first member: the callbacks cast
 * compressor->dest back to this struct. The buffer doubles up to limit;
 * past it, overflow is set and the compressor's error_exit runs with
 * JERR_BUFFER_SIZE. After jpeg_finish_compress(), output_length is the
 * encoded size. The caller owns buffer and frees it with g_free().
 */
typedef struct {
    struct jpeg_destination_mgr base;
    guint8 *buffer;
    size_t capacity;
    size_t limit;
    size_t output_length;
    gboolean overflow;
} JpegBoundedDestination;

void wpe_jpeg_destination_attach(j_compress_ptr compressor,
                                 JpegBoundedDestination *destination);

#endif
