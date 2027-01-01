// SPDX-License-Identifier: LGPL-2.1-or-later
/*****************************************************************************
 * dovi_rpu.h: Dolby Vision metadata (RPU) parsing
 *****************************************************************************
 * Copyright © 2027 NitPlayer authors
 *****************************************************************************/
#ifndef VLC_DOVI_RPU_H
#define VLC_DOVI_RPU_H

#include <vlc_common.h>
#include <vlc_ancillary.h>
#include <vlc_es.h>

/**
 * Finds the Dolby Vision profile of an HEVC stream from the metadata of a
 * picture, for files that don't announce it.
 *
 * \param i_nal_length_size size of the length before the NAL units, or 0 if
 *        they have start codes
 * \return the profile, or 0 if there isn't any
 */
unsigned dovi_rpu_FindHEVCProfile( const uint8_t *p_data, size_t i_data,
                                   uint8_t i_nal_length_size );

/** Describes a single track HEVC stream of a profile found in this way */
void dovi_rpu_SetHEVCProfile( video_format_t *, unsigned profile );

/** Parser keeping what later pictures can refer to */
typedef struct dovi_rpu_parser dovi_rpu_parser_t;

dovi_rpu_parser_t *dovi_rpu_parser_New( void );
void dovi_rpu_parser_Reset( dovi_rpu_parser_t * );
#define dovi_rpu_parser_Delete( p ) free( p )

/**
 * Parses the metadata of an AV1 picture.
 *
 * \param p_data ITU-T T.35 payload, without the country code
 * \return VLC_SUCCESS if the output was filled, VLC_ENOTSUP if the payload is
 *         something else than Dolby Vision, VLC_EGENERIC if it isn't valid
 */
int dovi_rpu_ParseT35( dovi_rpu_parser_t *, const uint8_t *p_data, size_t i_data,
                       vlc_video_dovi_metadata_t *out );

#endif
