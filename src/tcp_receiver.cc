#include "tcp_receiver.hh"
#include "debug.hh"

#include <algorithm>

using namespace std;

uint64_t TCPReceiver::ackno_absolute() const
{
  uint64_t ack = 0;
  if ( not isn_.has_value() ) {
    return ack;
  }

  ack = 1 + reassembler_.writer().bytes_pushed();
  if ( reassembler_.writer().is_closed() ) {
    ack += 1;
  }

  return ack;
}

void TCPReceiver::receive( TCPSenderMessage message )
{
  if ( message.RST ) {
    reassembler_.reader().set_error();
    return;
  }

  if ( not isn_.has_value() ) {
    if ( not message.SYN ) {
      return;
    }
    isn_ = message.seqno;
  }

  const uint64_t checkpoint = ackno_absolute();
  const uint64_t seq_absolute = message.seqno.unwrap( *isn_, checkpoint );
  const uint64_t data_absolute = seq_absolute + ( message.SYN ? 1 : 0 );
  if ( data_absolute == 0 ) {
    return;
  }

  const uint64_t first_index = data_absolute - 1;

  if ( message.payload.empty() && not message.FIN ) {
    return;
  }

  reassembler_.insert( first_index, std::move( message.payload ), message.FIN );
}

TCPReceiverMessage TCPReceiver::send() const
{
  TCPReceiverMessage msg {};

  if ( reassembler_.reader().has_error() ) {
    msg.RST = true;
  }

  const auto window = reassembler_.writer().available_capacity();
  msg.window_size = static_cast<uint16_t>( min<uint64_t>( UINT16_MAX, window ) );

  if ( isn_.has_value() ) {
    const uint64_t ack_absolute = ackno_absolute();
    msg.ackno = Wrap32::wrap( ack_absolute, *isn_ );
  }

  return msg;
}
