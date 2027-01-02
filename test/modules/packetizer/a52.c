// SPDX-License-Identifier: LGPL-2.1-or-later
/*****************************************************************************
 * a52.c: tests for the E-AC-3 bitstream information and Dolby Atmos
 *****************************************************************************
 * Copyright © 2027 VLC authors and VideoLAN
 *
 * Authors: C VAIBHAV
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#ifdef NDEBUG
 #undef NDEBUG
#endif

#include <assert.h>
#include <stdio.h>
#include <vlc_common.h>
#include <vlc_es.h>
#include "../modules/packetizer/a52.h"

struct eac3_params
{
    const char *name;
    uint8_t strmtyp;
    uint8_t numblkscod;
    uint8_t acmod;
    uint8_t mixdef;
    uint8_t mixdeflen;      /* with mixdef 3 */
    bool mixmdate;
    bool blkmixcfg;         /* in every other block, if there are several */
    uint8_t bsmod;
    bool audprodie;
    bool addbsie;
    bool short_addbsi;      /* a single byte, too short for JOC */
    bool joc;               /* with addbsie */
};

/* Writes the bitstream information, cf. ETSI TS 102 366 E.1.2.2 */
static void write_bsi( bs_t *s, const struct eac3_params *p )
{
    static const uint8_t blocks[] = { 1, 2, 3, 6 };

    bs_write( s, 16, 0x0b77 );
    bs_write( s, 2, p->strmtyp );
    bs_write( s, 3, 0 );    /* substreamid */
    bs_write( s, 11, 767 ); /* frmsiz */
    bs_write( s, 2, 0 );    /* fscod */
    bs_write( s, 2, p->numblkscod );
    bs_write( s, 3, p->acmod );
    bs_write( s, 1, 1 );    /* lfeon */
    bs_write( s, 5, 16 );   /* bsid */
    bs_write( s, 5, 31 );   /* dialnorm */
    bs_write( s, 1, 1 );    /* compre */
    bs_write( s, 8, 0xff ); /* compr */
    if( p->strmtyp == EAC3_STRMTYP_DEPENDENT )
        bs_write( s, 1, 0 ); /* chanmape */

    bs_write( s, 1, p->mixmdate );
    if( p->mixmdate )
    {
        if( p->acmod > 2 )
        {
            bs_write( s, 2, 3 ); /* dmixmod */
            if( p->acmod & 1 )
                bs_write( s, 6, 0x3f ); /* ltrtcmixlev, lorocmixlev */
            if( p->acmod & 4 )
                bs_write( s, 6, 0x3f ); /* ltrtsurmixlev, lorosurmixlev */
        }
        bs_write( s, 1, 1 );    /* lfemixlevcode */
        bs_write( s, 5, 0x1f ); /* lfemixlevcod */
        if( p->strmtyp == EAC3_STRMTYP_INDEPENDENT )
        {
            bs_write( s, 1, 0 ); /* pgmscle */
            bs_write( s, 1, 0 ); /* extpgmscle */
            bs_write( s, 2, p->mixdef );
            if( p->mixdef == 1 )
                bs_write( s, 5, 0x1f );
            else if( p->mixdef == 2 )
                bs_write( s, 12, 0xfff );
            else if( p->mixdef == 3 )
            {
                bs_write( s, 5, p->mixdeflen );
                for( unsigned i = 0; i < p->mixdeflen + 2u; i++ )
                    bs_write( s, 8, 0xff );
            }
            if( p->acmod < 2 )
                bs_write( s, 1, 0 ); /* paninfoe */
            bs_write( s, 1, p->blkmixcfg ); /* frmmixcfginfoe */
            if( p->blkmixcfg )
            {
                for( unsigned i = 0; i < blocks[p->numblkscod]; i++ )
                {
                    const bool has_info = !( i & 1 );
                    if( p->numblkscod != 0 )
                        bs_write( s, 1, has_info ); /* blkmixcfginfoe */
                    if( has_info )
                        bs_write( s, 5, 0x1f ); /* blkmixcfginfo */
                }
            }
        }
    }

    bs_write( s, 1, 1 ); /* infomdate */
    bs_write( s, 3, p->bsmod );
    bs_write( s, 2, 3 ); /* copyrightb, origbs */
    if( p->acmod == 2 )
        bs_write( s, 4, 0xf ); /* dsurmod, dheadphonmod */
    if( p->acmod >= 6 )
        bs_write( s, 2, 3 ); /* dsurexmod */
    bs_write( s, 1, p->audprodie );
    if( p->audprodie )
        bs_write( s, 8, 0xff ); /* mixlevel, roomtyp, adconvtyp */
    bs_write( s, 1, 1 ); /* sourcefscod */

    if( p->strmtyp == EAC3_STRMTYP_INDEPENDENT && p->numblkscod != 3 )
        bs_write( s, 1, 1 ); /* convsync */
    if( p->strmtyp == EAC3_STRMTYP_AC3_CONVERT )
    {
        if( p->numblkscod != 3 )
            bs_write( s, 1, 1 ); /* blkid */
        bs_write( s, 6, 0x3f ); /* frmsizecod */
    }

    bs_write( s, 1, p->addbsie );
    if( p->addbsie )
    {
        /* cf. ETSI TS 103 420, 8.3 */
        bs_write( s, 6, p->short_addbsi ? 0 : 1 ); /* addbsil */
        bs_write( s, 7, 0 ); /* reserved */
        bs_write( s, 1, p->joc ); /* flag_ec3_extension_type_a */
        if( !p->short_addbsi )
            bs_write( s, 8, 16 ); /* complexity_index_type_a */
    }
}

static void test_bsi( const struct eac3_params *p )
{
    uint8_t buf[VLC_A52_EAC3_HEADER_SIZE] = { 0 };
    bs_t s;

    fprintf( stderr, "testing %s\n", p->name );
    bs_write_init( &s, buf, sizeof(buf) );
    write_bsi( &s, p );
    assert( !bs_error( &s ) );

    struct vlc_a52_bitstream_info bs;
    int ret = vlc_a52_ParseEac3BitstreamInfo( &bs, &buf[2], sizeof(buf) - 2 );
    assert( ret == VLC_SUCCESS );
    assert( bs.eac3.strmtyp == p->strmtyp );
    assert( bs.eac3.i_numblkscod == p->numblkscod );
    assert( bs.i_acmod == p->acmod );
    assert( bs.i_lfeon == 1 );
    assert( bs.i_bsid == 16 );
    assert( bs.i_bsmod == p->bsmod );
    assert( bs.eac3.b_joc == ( p->joc && !p->short_addbsi ) );
    assert( vlc_a52_frame_HasJOC( buf, sizeof(buf) ) == bs.eac3.b_joc );
    /* a truncated frame is not an error, but tells nothing */
    assert( !vlc_a52_frame_HasJOC( buf, VLC_A52_MIN_HEADER_SIZE ) );
}

int main( void )
{
    static const struct eac3_params params[] = {
        { .name = "no mixing metadata", .numblkscod = 3, .acmod = 7, .bsmod = 5 },
        { .name = "mixing metadata", .numblkscod = 3, .acmod = 7,
          .mixmdate = true, .bsmod = 5 },
        { .name = "mixing metadata, stereo", .numblkscod = 3, .acmod = 2,
          .mixmdate = true, .mixdef = 1, .bsmod = 2 },
        { .name = "mixing metadata, mono", .numblkscod = 3, .acmod = 1,
          .mixmdate = true, .mixdef = 2, .bsmod = 2 },
        { .name = "mixing metadata of variable size", .numblkscod = 3, .acmod = 7,
          .mixmdate = true, .mixdef = 3, .mixdeflen = 3, .bsmod = 5 },
        { .name = "mixing metadata per block", .numblkscod = 3, .acmod = 7,
          .mixmdate = true, .blkmixcfg = true, .bsmod = 5 },
        { .name = "mixing metadata per block, single block", .acmod = 7,
          .mixmdate = true, .blkmixcfg = true, .bsmod = 5 },
        { .name = "mixing metadata per block, two blocks", .numblkscod = 1, .acmod = 7,
          .mixmdate = true, .blkmixcfg = true, .bsmod = 5 },
        { .name = "mixing metadata per block, three blocks", .numblkscod = 2, .acmod = 7,
          .mixmdate = true, .blkmixcfg = true, .bsmod = 5 },
        { .name = "dependent stream", .strmtyp = EAC3_STRMTYP_DEPENDENT,
          .numblkscod = 3, .acmod = 7, .mixmdate = true, .bsmod = 5 },
        { .name = "other additional information", .numblkscod = 3, .acmod = 7,
          .bsmod = 5, .addbsie = true },
        { .name = "JOC", .numblkscod = 3, .acmod = 7, .bsmod = 5,
          .addbsie = true, .joc = true },
        { .name = "JOC, stereo", .numblkscod = 3, .acmod = 2, .bsmod = 2,
          .audprodie = true, .addbsie = true, .joc = true },
        { .name = "JOC, all the metadata", .numblkscod = 3, .acmod = 7,
          .mixmdate = true, .mixdef = 3, .mixdeflen = 3, .blkmixcfg = true,
          .bsmod = 5, .audprodie = true, .addbsie = true, .joc = true },
        { .name = "JOC, two blocks", .numblkscod = 1, .acmod = 7,
          .mixmdate = true, .blkmixcfg = true, .bsmod = 5,
          .addbsie = true, .joc = true },
        { .name = "JOC, dependent stream", .strmtyp = EAC3_STRMTYP_DEPENDENT,
          .numblkscod = 3, .acmod = 7, .mixmdate = true, .bsmod = 5,
          .addbsie = true, .joc = true },
        { .name = "additional information too short for JOC", .numblkscod = 3,
          .acmod = 7, .bsmod = 5, .addbsie = true, .joc = true,
          .short_addbsi = true },
        { .name = "JOC, converted from AC-3", .strmtyp = EAC3_STRMTYP_AC3_CONVERT,
          .numblkscod = 3, .acmod = 7, .bsmod = 5, .addbsie = true, .joc = true },
        { .name = "JOC, converted from AC-3, two blocks",
          .strmtyp = EAC3_STRMTYP_AC3_CONVERT, .numblkscod = 1, .acmod = 7,
          .bsmod = 5, .addbsie = true, .joc = true },
    };

    for( size_t i = 0; i < ARRAY_SIZE(params); i++ )
        test_bsi( &params[i] );
    return 0;
}
