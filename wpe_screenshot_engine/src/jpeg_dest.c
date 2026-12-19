#include "jpeg_dest.h"

#include <jerror.h>

static void
jpeg_destination_init(j_compress_ptr compressor)
{
    JpegBoundedDestination *destination =
        (JpegBoundedDestination *) compressor->dest;
    destination->base.next_output_byte = destination->buffer;
    destination->base.free_in_buffer = destination->capacity;
}

static boolean
jpeg_destination_full(j_compress_ptr compressor)
{
    JpegBoundedDestination *destination =
        (JpegBoundedDestination *) compressor->dest;
    if (destination->capacity >= destination->limit) {
        destination->overflow = TRUE;
        ERREXIT(compressor, JERR_BUFFER_SIZE);
        return FALSE;
    }
    /*
     * libjpeg treats the whole buffer as full here, and free_in_buffer need
     * not be current (libjpeg-turbo's Huffman encoder passes a stale value),
     * so ignore next_output_byte/free_in_buffer.
     */
    size_t written = destination->capacity;
    size_t capacity =
        destination->capacity > destination->limit - destination->capacity
            ? destination->limit
            : destination->capacity * 2u;
    guint8 *buffer = g_try_realloc(destination->buffer, capacity);
    if (!buffer) {
        ERREXIT(compressor, JERR_OUT_OF_MEMORY);
        return FALSE;
    }
    destination->buffer = buffer;
    destination->capacity = capacity;
    destination->base.next_output_byte = buffer + written;
    destination->base.free_in_buffer = capacity - written;
    return TRUE;
}

static void
jpeg_destination_finish(j_compress_ptr compressor)
{
    JpegBoundedDestination *destination =
        (JpegBoundedDestination *) compressor->dest;
    destination->output_length = destination->capacity -
                                 destination->base.free_in_buffer;
}

void
wpe_jpeg_destination_attach(j_compress_ptr compressor,
                            JpegBoundedDestination *destination)
{
    destination->base.init_destination = jpeg_destination_init;
    destination->base.empty_output_buffer = jpeg_destination_full;
    destination->base.term_destination = jpeg_destination_finish;
    compressor->dest = &destination->base;
}
