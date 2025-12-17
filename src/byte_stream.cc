#include "byte_stream.hh"
#include "debug.hh"

#include <algorithm>

using namespace std;

ByteStream::ByteStream( uint64_t capacity ) : capacity_( capacity ) {}

namespace {
constexpr uint64_t trim_threshold = 4096;
}

void ByteStream::trim_buffer()
{
  if ( head_ == 0 ) {
    return;
  }

  if ( head_ >= trim_threshold || head_ * 2 >= buffer_.size() ) {
    buffer_.erase( 0, static_cast<size_t>( head_ ) );
    head_ = 0;
  }
}

// Push data to stream, but only as much as available capacity allows.
void Writer::push( string data )
{
  const uint64_t writable = min<uint64_t>( data.size(), available_capacity() );
  buffer_.append( data.data(), static_cast<size_t>( writable ) );
  bytes_pushed_ += writable;
}

// Signal that the stream has reached its ending. Nothing more will be written.
void Writer::close()
{
  closed_ = true;
}

// Has the stream been closed?
bool Writer::is_closed() const
{
  return closed_;
}

// How many bytes can be pushed to the stream right now?
uint64_t Writer::available_capacity() const
{
  return capacity_ - buffered_bytes();
}

// Total number of bytes cumulatively pushed to the stream
uint64_t Writer::bytes_pushed() const
{
  return bytes_pushed_;
}

// Peek at the next bytes in the buffer -- ideally as many as possible.
// It's not required to return a string_view of the *whole* buffer, but
// if the peeked string_view is only one byte at a time, it will probably force
// the caller to do a lot of extra work.
string_view Reader::peek() const
{
  const uint64_t buffered = buffered_bytes();
  return { buffer_.data() + head_, static_cast<size_t>( buffered ) };
}

// Remove `len` bytes from the buffer.
void Reader::pop( uint64_t len )
{
  const uint64_t to_pop = min<uint64_t>( len, buffered_bytes() );
  head_ += to_pop;
  trim_buffer();
  bytes_popped_ += to_pop;
}

// Is the stream finished (closed and fully popped)?
bool Reader::is_finished() const
{
  return closed_ and buffered_bytes() == 0;
}

// Number of bytes currently buffered (pushed and not popped)
uint64_t Reader::bytes_buffered() const
{
  return buffered_bytes();
}

// Total number of bytes cumulatively popped from stream
uint64_t Reader::bytes_popped() const
{
  return bytes_popped_;
}
