// Game_Music_Emu https://bitbucket.org/mpyne/game-music-emu/

#include "Vgm_Emu.h"

#include <math.h>
#include <string.h>
#include "blargg_endian.h"

/* Copyright (C) 2003-2006 Shay Green. This module is free software; you
can redistribute it and/or modify it under the terms of the GNU Lesser
General Public License as published by the Free Software Foundation; either
version 2.1 of the License, or (at your option) any later version. This
module is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public License for more
details. You should have received a copy of the GNU Lesser General Public
License along with this module; if not, write to the Free Software Foundation,
Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA */

#include "blargg_source.h"

enum {
	cmd_gg_stereo       = 0x4F,
	cmd_psg             = 0x50,
	cmd_ym2413          = 0x51,
	cmd_ym2612_port0    = 0x52,
	cmd_ym2612_port1    = 0x53,
	cmd_ym2151          = 0x54,
	cmd_delay           = 0x61,
	cmd_delay_735       = 0x62,
	cmd_delay_882       = 0x63,
	cmd_byte_delay      = 0x64,
	cmd_end             = 0x66,
	cmd_data_block      = 0x67,
	cmd_short_delay     = 0x70,
	cmd_pcm_delay       = 0x80,
	cmd_pcm_seek        = 0xE0,
	
	cmd_gg_stereo_2     = 0x3F,
	cmd_psg_2           = 0x30,
	cmd_ym2413_2        = 0xA1,
	cmd_ym2612_2_port0  = 0xA2,
	cmd_ym2612_2_port1  = 0xA3,

	pcm_block_type      = 0x00,
	ym2612_dac_port     = 0x2A
};

inline int command_len( int command )
{
	switch ( command )
	{
		case 0x90: return 5;
		case 0x91: return 5;
		case 0x92: return 6;
		case 0x93: return 11;
		case 0x94: return 2;
		case 0x95: return 5;
	}

	switch ( command >> 4 )
	{
		case 0x03:
		case 0x04:
			return 2;
		
		case 0x05:
		case 0x0A:
		case 0x0B:
			return 3;
		
		case 0x0C:
		case 0x0D:
			return 4;
		
		case 0x0E:
		case 0x0F:
			return 5;
	}
	
	check( false );
	return 1;
}

void Vgm_Emu_Impl::reset_streams()
{
	pcm_block_count = 0;
	for ( int i = 0; i < max_dac_streams; i++ )
	{
		dac_streams[i].active = false;
		dac_streams[i].chip_type = 2; // YM2612 default
		dac_streams[i].port = 0;
		dac_streams[i].reg = ym2612_dac_port;
		dac_streams[i].bank_id = 0;
		dac_streams[i].step_size = 1;
		dac_streams[i].step_base = 0;
		dac_streams[i].frequency = 44100;
		dac_streams[i].sample_step = 1.0;
		dac_streams[i].data = nullptr;
		dac_streams[i].data_len = 0;
		dac_streams[i].data_pos = 0;
		dac_streams[i].loop = false;
		dac_streams[i].next_sample_time = 0.0;
	}
}

void Vgm_Emu_Impl::run_streams( vgm_time_t current_time )
{
	for ( int i = 0; i < max_dac_streams; i++ )
	{
		DacStream& s = dac_streams[i];
		if ( !s.active || !s.data || s.sample_step <= 0.0 )
			continue;

		while ( s.active && s.next_sample_time < (double)current_time )
		{
			if ( s.data_pos < s.data_len )
			{
				int sample_val = s.data[s.data_pos];
				vgm_time_t stime = (vgm_time_t)s.next_sample_time;
				if ( stime < 0 ) stime = 0;
				if ( stime >= current_time ) break;
				write_pcm( stime, sample_val );
				s.data_pos += s.step_size;
			}
			else
			{
				if ( s.loop && s.data_len > 0 )
				{
					s.data_pos = s.step_base;
					int sample_val = s.data[s.data_pos];
					vgm_time_t stime = (vgm_time_t)s.next_sample_time;
					if ( stime < 0 ) stime = 0;
					if ( stime >= current_time ) break;
					write_pcm( stime, sample_val );
					s.data_pos += s.step_size;
				}
				else
				{
					s.active = false;
					break;
				}
			}
			s.next_sample_time += s.sample_step;
		}
	}
}

template<class Emu>
inline void Ym_Emu<Emu>::begin_frame( short* p )
{
	require( enabled() );
	out = p;
	last_time = 0;
}

template<class Emu>
inline int Ym_Emu<Emu>::run_until( int time )
{
	int count = time - last_time;
	if ( count > 0 )
	{
		if ( last_time < 0 )
			return false;
		last_time = time;
		short* p = out;
		out += count * Emu::out_chan_count;
		Emu::run( count, p );
	}
	return true;
}
	
inline Vgm_Emu_Impl::fm_time_t Vgm_Emu_Impl::to_fm_time( vgm_time_t t ) const
{
	return (t * fm_time_factor + fm_time_offset) >> fm_time_bits;
}

inline blip_time_t Vgm_Emu_Impl::to_blip_time( vgm_time_t t ) const
{
	return (t * blip_time_factor) >> blip_time_bits;
}

void Vgm_Emu_Impl::write_pcm( vgm_time_t vgm_time, int amp )
{
	blip_time_t blip_time = to_blip_time( vgm_time );
	blip_resampled_time_t time = blip_time * blip_buf.factor_ + blip_buf.offset_;
	if ( (blip_long)(time >> BLIP_BUFFER_ACCURACY) >= blip_buf.buffer_size_ )
		return;

	int old = dac_amp;
	if ( old < 0 )
		old = 0x80;
	int delta = amp - old;
	dac_amp = amp;
	if ( dac_disabled != -1 )
		dac_synth.offset_inline( blip_time, delta, &blip_buf );
}

blip_time_t Vgm_Emu_Impl::run_commands( vgm_time_t end_time )
{
	vgm_time_t vgm_time = this->vgm_time; 
	byte const* pos = this->pos;
	if ( pos >= data_end )
	{
		set_track_ended();
		if ( pos > data_end )
			set_warning( "Stream lacked end event" );
	}
	
	while ( vgm_time < end_time && pos < data_end )
	{
		// TODO: be sure there are enough bytes left in stream for particular command
		// so we don't read past end
		switch ( *pos++ )
		{
		case cmd_end:
			pos = loop_begin; // if not looped, loop_begin == data_end
			break;
		
		case cmd_delay_735:
			vgm_time += 735;
			run_streams( vgm_time );
			break;
		
		case cmd_delay_882:
			vgm_time += 882;
			run_streams( vgm_time );
			break;
		
		case cmd_gg_stereo:
			psg[0].write_ggstereo( to_blip_time( vgm_time ), *pos++ );
			break;
		
		case cmd_psg:
			psg[0].write_data( to_blip_time( vgm_time ), *pos++ );
			break;
		
		case cmd_gg_stereo_2:
			psg[1].write_ggstereo( to_blip_time( vgm_time ), *pos++ );
			break;

		case cmd_psg_2:
			psg[1].write_data( to_blip_time( vgm_time ), *pos++ );
			break;

		case cmd_delay:
			vgm_time += pos [1] * 0x100L + pos [0];
			pos += 2;
			run_streams( vgm_time );
			break;
		
		case cmd_byte_delay:
			vgm_time += *pos++;
			run_streams( vgm_time );
			break;
		
		case cmd_ym2413:
			if ( ym2413[0].run_until( to_fm_time( vgm_time ) ) )
				ym2413[0].write( pos [0], pos [1] );
			pos += 2;
			break;

		case cmd_ym2413_2:
			if ( ym2413[1].run_until( to_fm_time( vgm_time ) ) )
				ym2413[1].write( pos [0], pos [1] );
			pos += 2;
			break;
		
		case cmd_ym2612_port0:
			if ( pos [0] == ym2612_dac_port )
			{
				write_pcm( vgm_time, pos [1] );
			}
			else if ( ym2612[0].run_until( to_fm_time( vgm_time ) ) )
			{
				if ( pos [0] == 0x2B )
				{
					dac_disabled = (pos [1] >> 7 & 1) - 1;
					dac_amp |= dac_disabled;
				}
				ym2612[0].write0( pos [0], pos [1] );
			}
			pos += 2;
			break;
		
		case cmd_ym2612_port1:
			if ( ym2612[0].run_until( to_fm_time( vgm_time ) ) )
				ym2612[0].write1( pos [0], pos [1] );
			pos += 2;
			break;

		case cmd_ym2612_2_port0:
			if ( pos [0] == ym2612_dac_port )
			{
				write_pcm( vgm_time, pos [1] );
			}
			else if ( ym2612[1].run_until( to_fm_time( vgm_time ) ) )
			{
				if ( pos [0] == 0x2B )
				{
					dac_disabled = (pos [1] >> 7 & 1) - 1;
					dac_amp |= dac_disabled;
				}
				ym2612[1].write0( pos [0], pos [1] );
			}
			pos += 2;
			break;

		case cmd_ym2612_2_port1:
			if ( ym2612[1].run_until( to_fm_time( vgm_time ) ) )
				ym2612[1].write1( pos [0], pos [1] );
			pos += 2;
			break;

		case cmd_data_block: {
			check( *pos == cmd_end );
			int type = pos [1];
			long size = get_le32( pos + 2 );
			pos += 6;
			if ( pcm_block_count < max_pcm_blocks )
			{
				pcm_blocks[pcm_block_count].data = pos;
				pcm_blocks[pcm_block_count].size = size;
				pcm_blocks[pcm_block_count].type = type;
				pcm_block_count++;
			}
			if ( type == pcm_block_type )
				pcm_data = pos;
			pos += size;
			break;
		}
		
		case cmd_pcm_seek:
			pcm_pos = pcm_data + pos [3] * 0x1000000L + pos [2] * 0x10000L +
					pos [1] * 0x100L + pos [0];
			pos += 4;
			break;

		case 0x90: { // Setup Stream Control
			int stream = pos [0];
			int chip_type = pos [1];
			int port = pos [2];
			int reg = pos [3];
			pos += 4;
			if ( stream < max_dac_streams )
			{
				dac_streams[stream].chip_type = chip_type;
				dac_streams[stream].port = port;
				dac_streams[stream].reg = reg;
			}
			break;
		}

		case 0x91: { // Set Stream Data
			int stream = pos [0];
			int bank_id = pos [1];
			int step_size = pos [2];
			int step_base = pos [3];
			pos += 4;
			if ( stream < max_dac_streams )
			{
				dac_streams[stream].bank_id = bank_id;
				dac_streams[stream].step_size = step_size ? step_size : 1;
				dac_streams[stream].step_base = step_base;
			}
			break;
		}

		case 0x92: { // Set Stream Frequency
			int stream = pos [0];
			uint32_t freq = (uint32_t)get_le32( pos + 1 );
			pos += 5;
			if ( stream < max_dac_streams )
			{
				dac_streams[stream].frequency = freq;
				dac_streams[stream].sample_step = (freq > 0) ? (44100.0 / (double)freq) : 1.0;
			}
			break;
		}

		case 0x93: { // Start Stream
			int stream = pos [0];
			uint32_t start_ofs = (uint32_t)get_le32( pos + 1 );
			int len_mode = pos [5];
			uint32_t len = (uint32_t)get_le32( pos + 6 );
			pos += 10;
			if ( stream < max_dac_streams && pcm_block_count > 0 )
			{
				DacStream& s = dac_streams[stream];
				s.active = true;
				const byte* blk_data = (s.bank_id < pcm_block_count) ? pcm_blocks[s.bank_id].data : pcm_data;
				long blk_size = (s.bank_id < pcm_block_count) ? pcm_blocks[s.bank_id].size : 0;
				if ( blk_data )
				{
					s.data = blk_data + start_ofs + s.step_base;
					s.data_len = (len > 0 && (long)len <= blk_size) ? (long)len : blk_size;
					s.data_pos = 0;
					s.loop = (len_mode & 0x80) != 0;
					s.next_sample_time = (double)vgm_time;
					if ( s.sample_step <= 0.0 ) s.sample_step = 1.0;
				}
			}
			break;
		}

		case 0x94: { // Stop Stream
			int stream = pos [0];
			pos += 1;
			if ( stream == 0xFF )
			{
				for ( int s = 0; s < max_dac_streams; s++ )
					dac_streams[s].active = false;
			}
			else if ( stream < max_dac_streams )
			{
				dac_streams[stream].active = false;
			}
			break;
		}

		case 0x95: { // Start Stream Fast Call
			int stream = pos [0];
			int block_id = (int)get_le16( pos + 1 );
			int flags = pos [3];
			pos += 4;
			if ( stream < max_dac_streams && block_id < pcm_block_count )
			{
				DacStream& s = dac_streams[stream];
				s.active = true;
				s.data = pcm_blocks[block_id].data + s.step_base;
				s.data_len = pcm_blocks[block_id].size;
				s.data_pos = 0;
				s.loop = (flags & 0x01) != 0;
				s.next_sample_time = (double)vgm_time;
				if ( s.sample_step <= 0.0 ) s.sample_step = 1.0;
			}
			break;
		}
		
		default:
			int cmd = pos [-1];
			switch ( cmd & 0xF0 )
			{
				case cmd_pcm_delay:
					write_pcm( vgm_time, *pcm_pos++ );
					vgm_time += cmd & 0x0F;
					break;
				
				case cmd_short_delay:
					vgm_time += (cmd & 0x0F) + 1;
					run_streams( vgm_time );
					break;
				
				case 0x50:
					pos += 2;
					break;
				
				default:
					pos += command_len( cmd ) - 1;
					set_warning( "Unknown stream event" );
			}
		}
	}
	run_streams( end_time );
	vgm_time -= end_time;
	for ( int i = 0; i < max_dac_streams; i++ )
	{
		if ( dac_streams[i].active )
		{
			dac_streams[i].next_sample_time -= (double)end_time;
			if ( dac_streams[i].next_sample_time < 0.0 )
				dac_streams[i].next_sample_time = 0.0;
		}
	}
	this->pos = pos;
	this->vgm_time = vgm_time;
	
	return to_blip_time( end_time );
}

int Vgm_Emu_Impl::play_frame( blip_time_t blip_time, int sample_count, sample_t* buf )
{
	// to do: timing is working mostly by luck
	
	int min_pairs = sample_count >> 1;
	int vgm_time = ((long) min_pairs << fm_time_bits) / fm_time_factor - 1;
	assert( to_fm_time( vgm_time ) <= min_pairs );
	int pairs = min_pairs;
	while ( (pairs = to_fm_time( vgm_time )) < min_pairs )
		vgm_time++;
	//debug_printf( "pairs: %d, min_pairs: %d\n", pairs, min_pairs );
	
	if ( ym2612[0].enabled() )
	{
		ym2612[0].begin_frame( buf );
		if ( ym2612[1].enabled() )
			ym2612[1].begin_frame( buf );
		memset( buf, 0, pairs * stereo * sizeof *buf );
	}
	else if ( ym2413[0].enabled() )
	{
		ym2413[0].begin_frame( buf );
		if ( ym2413[1].enabled() )
			ym2413[1].begin_frame( buf );
		memset( buf, 0, pairs * stereo * sizeof *buf );
	}
	
	run_commands( vgm_time );

	if ( ym2612[0].enabled() )
		ym2612[0].run_until( pairs );
	if ( ym2612[1].enabled() )
		ym2612[1].run_until( pairs );

	if ( ym2413[0].enabled() )
		ym2413[0].run_until( pairs );
	if ( ym2413[1].enabled() )
		ym2413[1].run_until( pairs );
	
	fm_time_offset = (vgm_time * fm_time_factor + fm_time_offset) -
			((long) pairs << fm_time_bits);
	
	psg[0].end_frame( blip_time );
	if ( psg_dual )
		psg[1].end_frame( blip_time );
	
	return pairs * stereo;
}

// Update pre-1.10 header FM rates by scanning commands
void Vgm_Emu_Impl::update_fm_rates( long* ym2413_rate, long* ym2612_rate ) const
{
	byte const* p = data + 0x40;
	while ( p < data_end )
	{
		switch ( *p )
		{
		case cmd_end:
			return;
		
		case cmd_psg:
		case cmd_byte_delay:
			p += 2;
			break;
		
		case cmd_delay:
			p += 3;
			break;
		
		case cmd_data_block:
			p += 7 + get_le32( p + 3 );
			break;
		
		case cmd_ym2413:
			*ym2612_rate = 0;
			return;
		
		case cmd_ym2612_port0:
		case cmd_ym2612_port1:
			*ym2612_rate = *ym2413_rate;
			*ym2413_rate = 0;
			return;
		
		case cmd_ym2151:
			*ym2413_rate = 0;
			*ym2612_rate = 0;
			return;
		
		default:
			p += command_len( *p );
		}
	}
}
