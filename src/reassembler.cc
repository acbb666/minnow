#include "reassembler.hh"
#include "debug.hh"

#include <algorithm>
#include <limits>

using namespace std;

namespace {
uint64_t safe_add( const uint64_t lhs, const uint64_t rhs )
{
  if ( rhs > numeric_limits<uint64_t>::max() - lhs ) {
    return numeric_limits<uint64_t>::max();
  }
  return lhs + rhs;
}

uint64_t clamp_size( const size_t value )
{
  if ( value >= numeric_limits<uint64_t>::max() ) {
    return numeric_limits<uint64_t>::max();
  }
  return static_cast<uint64_t>( value );
}
} // namespace

void Reassembler::insert( const uint64_t first_index, string data, const bool is_last_substring )
{
  const uint64_t data_len = clamp_size( data.size() );

  if ( is_last_substring ) {
    eof_received_ = true;
    eof_index_ = safe_add( first_index, data_len );
  }

  auto& writer = output_.writer();
  const uint64_t first_unassembled = writer.bytes_pushed();
  const uint64_t first_unacceptable = safe_add( first_unassembled, writer.available_capacity() );

  const uint64_t data_end = safe_add( first_index, data_len );

  const uint64_t start = max( first_unassembled, first_index );
  const uint64_t end = min( data_end, first_unacceptable );

  if ( start < end ) {
    const size_t offset = static_cast<size_t>( start - first_index );
    const size_t length = static_cast<size_t>( end - start );
    store_segment( start, data.substr( offset, length ) );
  }

  push_available();
}

void Reassembler::store_segment( uint64_t index, string data )
{
  if ( data.empty() ) {
    return;
  }

  uint64_t start = index;
  uint64_t end = safe_add( index, clamp_size( data.size() ) );

  auto iter = segments_.lower_bound( start );
  if ( iter != segments_.begin() ) {
    auto prev = iter;
    --prev;
    const uint64_t prev_end = safe_add( prev->first, clamp_size( prev->second.size() ) );
    if ( prev_end >= start ) {
      iter = prev;
    }
  }

  while ( iter != segments_.end() && iter->first <= end ) {
    const uint64_t seg_start = iter->first;
    const uint64_t seg_end = safe_add( seg_start, clamp_size( iter->second.size() ) );

    if ( seg_start < start ) {
      const size_t prefix_len = static_cast<size_t>( start - seg_start );
      data = iter->second.substr( 0, prefix_len ) + data;
      start = seg_start;
    }

    if ( seg_end > end ) {
      const size_t suffix_offset = static_cast<size_t>( end - seg_start );
      const size_t suffix_len = static_cast<size_t>( seg_end - end );
      data += iter->second.substr( suffix_offset, suffix_len );
      end = seg_end;
    }

    iter = segments_.erase( iter );
  }

  segments_.emplace( start, std::move( data ) );
}

void Reassembler::push_available()
{
  auto& writer = output_.writer();

  while ( not segments_.empty() ) {
    auto iter = segments_.begin();
    if ( iter->first != writer.bytes_pushed() ) {
      break;
    }

    string segment = std::move( iter->second );
    segments_.erase( iter );
    writer.push( std::move( segment ) );
  }

  if ( eof_received_ && writer.bytes_pushed() == eof_index_ ) {
    writer.close();
  }
}

uint64_t Reassembler::count_bytes_pending() const
{
  uint64_t total = 0;
  for ( const auto& [_, segment] : segments_ ) {
    total += segment.size();
  }
  return total;
}
