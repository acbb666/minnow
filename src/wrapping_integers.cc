#include "wrapping_integers.hh"
#include "debug.hh"

using namespace std;

Wrap32 Wrap32::wrap( uint64_t n, Wrap32 zero_point )
{
  const uint32_t offset = static_cast<uint32_t>( n );
  return zero_point + offset;
}

uint64_t Wrap32::unwrap( Wrap32 zero_point, uint64_t checkpoint ) const
{
  constexpr uint64_t mod = 1ull << 32;

  const uint64_t offset = static_cast<uint32_t>( raw_value_ - zero_point.raw_value_ );
  const uint64_t base = checkpoint & ~( mod - 1 );
  uint64_t candidate = base + offset;

  if ( candidate <= checkpoint ) {
    const uint64_t upper = candidate + mod;
    if ( upper > candidate && ( checkpoint - candidate ) > ( upper - checkpoint ) ) {
      candidate = upper;
    }
  } else {
    if ( candidate >= mod ) {
      const uint64_t lower = candidate - mod;
      if ( candidate - checkpoint > checkpoint - lower ) {
        candidate = lower;
      }
    }
  }

  return candidate;
}
