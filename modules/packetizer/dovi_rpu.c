// SPDX-License-Identifier: LGPL-2.1-or-later
/*****************************************************************************
 * dovi_rpu.c: Dolby Vision metadata (RPU) parsing
 *****************************************************************************
 * Copyright © 2021 Jan Ekström
 * Copyright © 2021-2024 Niklas Haas
 * Copyright © 2027 NitPlayer authors
 *
 * Based on libavcodec/dovi_rpu.c and libavcodec/dovi_rpudec.c from FFmpeg.
 *****************************************************************************/
#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <limits.h>
#include <string.h>

#include <vlc_block.h>
#include <vlc_bits.h>

#include "dovi_rpu.h"
#include "hevc_nal.h"
#include "hxxx_nal.h"
#include "hxxx_ep3b.h"

#define MAX_RPU_ID 15
#define MAX_RPU_SIZE 512

struct rpu_header
{
    unsigned profile;
    bool     coef_float;
    uint8_t  coef_log2_denom;
    bool     full_range;
    uint8_t  bl_bit_depth;
    uint8_t  el_bit_depth;
    uint8_t  vdr_bit_depth;
    uint8_t  dm_compression;
    bool     el_spatial_resampling;
    bool     disable_residual;
};

struct rpu_mapping
{
    bool valid;
    enum vlc_dovi_nlq_method_t nlq_method_idc;
    struct vlc_dovi_reshape_t curves[3];
    struct vlc_dovi_nlq_t nlq[3];
};

struct rpu_color
{
    bool valid;
    float nonlinear_offset[3];
    float nonlinear_matrix[9];
    float linear_matrix[9];
    uint16_t source_min_pq;
    uint16_t source_max_pq;
};

struct dovi_rpu_parser
{
    struct rpu_mapping mappings[MAX_RPU_ID + 1];
    struct rpu_color color;
};

static const struct rpu_color default_color =
{
    .valid = true,
    .nonlinear_matrix = {
        9575.f / 8192,      0.f / 8192, 14742.f / 8192,
        9575.f / 8192,  -1754.f / 8192, -4383.f / 8192,
        9575.f / 8192,  17372.f / 8192,     0.f / 8192,
    },
    .nonlinear_offset = { 1.f / 16, 1.f / 2, 1.f / 2 },
    .linear_matrix = {
        5845.f / 16384, 9702.f / 16384,  837.f / 16384,
        2568.f / 16384, 12256.f / 16384, 1561.f / 16384,
           0.f / 16384,  679.f / 16384, 15705.f / 16384,
    },
    .source_min_pq = 62,
    .source_max_pq = 3696,
};

static int ReadSigned( bs_t *bs, unsigned bits )
{
    const int val = bs_read( bs, bits );
    return val >= ( 1 << ( bits - 1 ) ) ? val - ( 1 << bits ) : val;
}

static int ParseHeader( bs_t *bs, struct rpu_header *hdr )
{
    if( bs_read( bs, 6 ) != 2 ) /* rpu_type */
        return VLC_ENOTSUP;

    const unsigned format = bs_read( bs, 11 );
    hdr->profile = bs_read( bs, 4 );
    bs_skip( bs, 4 ); /* vdr_rpu_level */

    /* nobody knows what the other formats look like */
    if( !bs_read1( bs ) || ( format & 0x700 ) )
        return VLC_ENOTSUP;

    bs_skip( bs, 1 ); /* chroma_resampling_explicit_filter_flag */
    switch( bs_read( bs, 2 ) )
    {
        case 0:
        {
            const unsigned denom = bs_read_ue( bs );
            if( denom < 13 || denom > 32 )
                return VLC_EGENERIC;
            hdr->coef_float = false;
            hdr->coef_log2_denom = denom;
            break;
        }
        case 1:
            hdr->coef_float = true;
            hdr->coef_log2_denom = 32;
            break;
        default:
            return VLC_EGENERIC;
    }

    bs_skip( bs, 2 ); /* vdr_rpu_normalized_idc */
    hdr->full_range = bs_read1( bs );

    const unsigned bl_depth = bs_read_ue( bs );
    const unsigned el_depth = bs_read_ue( bs ) & 0xff; /* above: ext_mapping_idc */
    const unsigned vdr_depth = bs_read_ue( bs );
    if( bl_depth > 8 || el_depth > 8 || vdr_depth > 8 )
        return VLC_EGENERIC;
    hdr->bl_bit_depth = bl_depth + 8;
    hdr->el_bit_depth = el_depth + 8;
    hdr->vdr_bit_depth = vdr_depth + 8;

    bs_skip( bs, 1 ); /* spatial_resampling_filter_flag */
    hdr->dm_compression = bs_read( bs, 3 );
    hdr->el_spatial_resampling = bs_read1( bs );
    hdr->disable_residual = bs_read1( bs );

    return bs_error( bs ) ? VLC_EGENERIC : VLC_SUCCESS;
}

static unsigned GuessHEVCProfile( bs_t *bs )
{
    struct rpu_header hdr;
    if( bs_read( bs, 8 ) != 25 /* prefix */ || ParseHeader( bs, &hdr ) != VLC_SUCCESS )
        return 0;

    switch( hdr.profile )
    {
        case 0:
            return hdr.full_range ? 5 : 0;
        case 1:
            if( !hdr.el_spatial_resampling || hdr.disable_residual )
                return 8;
            return hdr.vdr_bit_depth == 12 ? 7 : 4;
        default:
            return 0;
    }
}

unsigned dovi_rpu_FindHEVCProfile( const uint8_t *p_data, size_t i_data,
                                   uint8_t i_nal_length_size )
{
    hxxx_iterator_ctx_t it;
    hxxx_iterator_init( &it, p_data, i_data, i_nal_length_size );

    const uint8_t *p_nal;
    size_t i_nal;
    while( i_nal_length_size ? hxxx_iterate_next( &it, &p_nal, &i_nal )
                             : hxxx_annexb_iterate_next( &it, &p_nal, &i_nal ) )
    {
        if( i_nal < 3 || hevc_getNALType( p_nal ) != HEVC_NAL_DOVI_RPU )
            continue;

        bs_t bs;
        struct hxxx_bsfw_ep3b_ctx_s ctx;
        hxxx_bsfw_ep3b_ctx_init( &ctx );
        bs_init_custom( &bs, p_nal + 2, i_nal - 2, &hxxx_bsfw_ep3b_callbacks, &ctx );
        return GuessHEVCProfile( &bs );
    }
    return 0;
}

void dovi_rpu_SetHEVCProfile( video_format_t *fmt, unsigned profile )
{
    memset( &fmt->dovi, 0, sizeof(fmt->dovi) );
    fmt->dovi.version_major = 1;
    fmt->dovi.profile = profile;
    fmt->dovi.rpu_present = true;
    fmt->dovi.bl_present = true;
    fmt->dovi.el_present = profile == 4 || profile == 7;
    if( profile == 7 )
        fmt->dovi.bl_signal_compatibility_id = 6;
    else if( profile == 8 )
        fmt->dovi.bl_signal_compatibility_id =
            fmt->transfer == TRANSFER_FUNC_SMPTE_ST2084 ? 1 :
            fmt->transfer == TRANSFER_FUNC_HLG ? 4 : 2;
}

static int64_t ReadCoef( bs_t *bs, const struct rpu_header *hdr, bool has_sign )
{
    if( hdr->coef_float )
    {
        union { uint32_t u; float f; } val = { .u = bs_read( bs, 32 ) };
        /* also refuses NaN */
        if( !( val.f > -1024.f && val.f < 1024.f ) )
        {
            bs->b_error = true;
            return 0;
        }
        return val.f * (float)( INT64_C(1) << hdr->coef_log2_denom );
    }

    const int64_t ipart = has_sign ? (int64_t) bs_read_se( bs ) : (int64_t) bs_read_ue( bs );
    const uint32_t fpart = bs_read( bs, hdr->coef_log2_denom );
    if( ipart < -( INT64_C(1) << 30 ) || ipart > ( INT64_C(1) << 30 ) )
    {
        bs->b_error = true;
        return 0;
    }
    return ipart * ( INT64_C(1) << hdr->coef_log2_denom ) + fpart;
}

static int ParseCurve( bs_t *bs, const struct rpu_header *hdr, struct vlc_dovi_reshape_t *curve )
{
    for( unsigned i = 0; i < curve->num_pivots - 1u; i++ )
    {
        switch( bs_read_ue( bs ) )
        {
            case VLC_DOVI_RESHAPE_POLYNOMIAL:
            {
                const unsigned order = bs_read_ue( bs ) + 1;
                if( order > 2 )
                    return VLC_EGENERIC;
                if( order == 1 && bs_read1( bs ) ) /* linear_interp_flag */
                    return VLC_ENOTSUP;
                curve->mapping_idc[i] = VLC_DOVI_RESHAPE_POLYNOMIAL;
                curve->poly_order[i] = order;
                for( unsigned k = 0; k <= order; k++ )
                    curve->poly_coef[i][k] = ReadCoef( bs, hdr, true );
                break;
            }
            case VLC_DOVI_RESHAPE_MMR:
            {
                const unsigned order = bs_read( bs, 2 ) + 1;
                if( order > 3 )
                    return VLC_EGENERIC;
                curve->mapping_idc[i] = VLC_DOVI_RESHAPE_MMR;
                curve->mmr_order[i] = order;
                curve->mmr_constant[i] = ReadCoef( bs, hdr, true );
                for( unsigned j = 0; j < order; j++ )
                    for( unsigned k = 0; k < 7; k++ )
                        curve->mmr_coef[i][j][k] = ReadCoef( bs, hdr, true );
                break;
            }
            default:
                return VLC_EGENERIC;
        }
    }
    return VLC_SUCCESS;
}

static int ParseMapping( bs_t *bs, const struct rpu_header *hdr, struct rpu_mapping *map )
{
    memset( map, 0, sizeof(*map) );

    bs_read_ue( bs ); /* mapping_color_space */
    bs_read_ue( bs ); /* mapping_chroma_format_idc */

    for( size_t c = 0; c < ARRAY_SIZE(map->curves); c++ )
    {
        struct vlc_dovi_reshape_t *curve = &map->curves[c];
        const unsigned pivots = bs_read_ue( bs ) + 2;
        if( pivots > ARRAY_SIZE(curve->pivots) )
            return VLC_EGENERIC;
        curve->num_pivots = pivots;
        unsigned pivot = 0;
        for( unsigned i = 0; i < pivots; i++ )
        {
            pivot += bs_read( bs, hdr->bl_bit_depth );
            curve->pivots[i] = __MIN( pivot, UINT16_MAX );
        }
    }

    if( hdr->disable_residual )
        map->nlq_method_idc = VLC_DOVI_NLQ_NONE;
    else
    {
        if( bs_read( bs, 3 ) != VLC_DOVI_NLQ_LINEAR_DZ )
            return VLC_ENOTSUP;
        map->nlq_method_idc = VLC_DOVI_NLQ_LINEAR_DZ;
        bs_skip( bs, 2 * hdr->bl_bit_depth ); /* nlq_pivots */
    }

    bs_read_ue( bs ); /* num_x_partitions */
    bs_read_ue( bs ); /* num_y_partitions */

    for( size_t c = 0; c < ARRAY_SIZE(map->curves); c++ )
    {
        int ret = ParseCurve( bs, hdr, &map->curves[c] );
        if( ret != VLC_SUCCESS )
            return ret;
    }

    if( map->nlq_method_idc == VLC_DOVI_NLQ_LINEAR_DZ )
        for( size_t c = 0; c < ARRAY_SIZE(map->nlq); c++ )
        {
            struct vlc_dovi_nlq_t *nlq = &map->nlq[c];
            nlq->offset_depth = hdr->el_bit_depth;
            nlq->offset = bs_read( bs, hdr->el_bit_depth );
            nlq->hdr_in_max = ReadCoef( bs, hdr, false );
            nlq->dz_slope = ReadCoef( bs, hdr, false );
            nlq->dz_threshold = ReadCoef( bs, hdr, false );
        }

    map->valid = !bs_error( bs );
    return map->valid ? VLC_SUCCESS : VLC_EGENERIC;
}

static int ParseColor( bs_t *bs, struct rpu_color *color )
{
    for( size_t i = 0; i < ARRAY_SIZE(color->nonlinear_matrix); i++ )
        color->nonlinear_matrix[i] = ReadSigned( bs, 16 ) / 8192.f;
    for( size_t i = 0; i < ARRAY_SIZE(color->nonlinear_offset); i++ )
        color->nonlinear_offset[i] = bs_read( bs, 32 ) / (float)( 1 << 28 );
    for( size_t i = 0; i < ARRAY_SIZE(color->linear_matrix); i++ )
        color->linear_matrix[i] = ReadSigned( bs, 16 ) / 16384.f;

    bs_skip( bs, 3 * 16 + 32 ); /* signal_eotf and its parameters */
    bs_skip( bs, 5 + 2 + 2 + 2 ); /* signal depth, color space, chroma format, range */
    color->source_min_pq = bs_read( bs, 12 );
    color->source_max_pq = bs_read( bs, 12 );
    bs_skip( bs, 10 ); /* source_diagonal */

    color->valid = !bs_error( bs );
    return color->valid ? VLC_SUCCESS : VLC_EGENERIC;
}

/* Only the brightness of the scene is used */
static void ParseLevel1( bs_t *bs, vlc_video_dovi_metadata_t *out )
{
    unsigned count = bs_read_ue( bs );
    bs_align( bs );

    while( count-- && !bs_error( bs ) )
    {
        const unsigned size = bs_read_ue( bs );
        const unsigned level = bs_read( bs, 8 );
        if( size > MAX_RPU_SIZE )
            return;
        if( level != 1 || size * 8 < 3 * 12 )
        {
            bs_skip( bs, size * 8 );
            continue;
        }
        const uint16_t min_pq = bs_read( bs, 12 );
        const uint16_t max_pq = bs_read( bs, 12 );
        const uint16_t avg_pq = bs_read( bs, 12 );
        if( !bs_error( bs ) )
        {
            out->scene.min_pq = min_pq;
            out->scene.max_pq = max_pq;
            out->scene.avg_pq = avg_pq;
        }
        return;
    }
}

static int ParseRPU( dovi_rpu_parser_t *p, bs_t *bs, vlc_video_dovi_metadata_t *out )
{
    struct rpu_header hdr;
    int ret = ParseHeader( bs, &hdr );
    if( ret != VLC_SUCCESS )
        return ret;

    const bool has_dm = bs_read1( bs );
    if( hdr.dm_compression > 1 || ( hdr.dm_compression && !has_dm ) )
        return VLC_ENOTSUP;

    const bool use_previous = bs_read1( bs );
    unsigned id = bs_read_ue( bs );
    if( id > MAX_RPU_ID )
        return VLC_EGENERIC;
    if( use_previous )
    {
        if( !p->mappings[id].valid )
            id = 0;
        if( !p->mappings[id].valid )
            return VLC_EGENERIC;
    }
    else
    {
        ret = ParseMapping( bs, &hdr, &p->mappings[id] );
        if( ret != VLC_SUCCESS )
        {
            p->mappings[id].valid = false;
            return ret;
        }
    }
    const struct rpu_mapping *map = &p->mappings[id];

    memset( &out->scene, 0, sizeof(out->scene) );
    const struct rpu_color *color = &default_color;
    if( has_dm )
    {
        bs_read_ue( bs ); /* affected_dm_metadata_id */
        bs_read_ue( bs ); /* current_dm_metadata_id */
        bs_read_ue( bs ); /* scene_refresh_flag */
        if( !hdr.dm_compression && ParseColor( bs, &p->color ) != VLC_SUCCESS )
            return VLC_EGENERIC;
        if( !p->color.valid )
            return VLC_EGENERIC;
        color = &p->color;
        ParseLevel1( bs, out );
    }

    out->coef_log2_denom = hdr.coef_log2_denom;
    out->bl_bit_depth = hdr.bl_bit_depth;
    out->el_bit_depth = hdr.el_bit_depth;
    out->nlq_method_idc = map->nlq_method_idc;
    static_assert( sizeof(out->curves) == sizeof(map->curves), "struct mismatch" );
    static_assert( sizeof(out->nlq) == sizeof(map->nlq), "struct mismatch" );
    memcpy( out->curves, map->curves, sizeof(out->curves) );
    memcpy( out->nlq, map->nlq, sizeof(out->nlq) );
    memcpy( out->nonlinear_offset, color->nonlinear_offset, sizeof(out->nonlinear_offset) );
    memcpy( out->nonlinear_matrix, color->nonlinear_matrix, sizeof(out->nonlinear_matrix) );
    memcpy( out->linear_matrix, color->linear_matrix, sizeof(out->linear_matrix) );
    out->source_min_pq = color->source_min_pq;
    out->source_max_pq = color->source_max_pq;
    return VLC_SUCCESS;
}

dovi_rpu_parser_t *dovi_rpu_parser_New( void )
{
    return calloc( 1, sizeof(dovi_rpu_parser_t) );
}

void dovi_rpu_parser_Reset( dovi_rpu_parser_t *p )
{
    for( size_t i = 0; i < ARRAY_SIZE(p->mappings); i++ )
        p->mappings[i].valid = false;
    p->color.valid = false;
}

int dovi_rpu_ParseT35( dovi_rpu_parser_t *p, const uint8_t *p_data, size_t i_data,
                       vlc_video_dovi_metadata_t *out )
{
    /* Dolby's provider code, then the code of this kind of metadata */
    static const uint8_t prefix[] = { 0x00, 0x3b, 0x00, 0x00, 0x08, 0x00 };
    if( i_data <= sizeof(prefix) || memcmp( p_data, prefix, sizeof(prefix) ) )
        return VLC_ENOTSUP;

    bs_t bs;
    bs_init( &bs, p_data + sizeof(prefix), i_data - sizeof(prefix) );

    /* EMDF container, always with the same header */
    if( bs_read( &bs, 27 ) != 0x01be6841 )
        return VLC_EGENERIC;
    unsigned size = bs_read( &bs, 8 );
    while( bs_read1( &bs ) )
    {
        size = ( ( size + 1 ) << 8 ) | bs_read( &bs, 8 );
        if( size > MAX_RPU_SIZE )
            return VLC_EGENERIC;
    }

    /* the metadata isn't byte aligned in there, but relies on its own alignment */
    uint8_t rpu[MAX_RPU_SIZE];
    for( unsigned i = 0; i < size; i++ )
        rpu[i] = bs_read( &bs, 8 );
    if( bs_error( &bs ) )
        return VLC_EGENERIC;

    bs_init( &bs, rpu, size );
    return ParseRPU( p, &bs, out );
}
