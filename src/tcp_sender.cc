#include "tcp_sender.hh"
#include "debug.hh"
#include "tcp_config.hh"

using namespace std;

// How many sequence numbers are outstanding?
uint64_t TCPSender::sequence_numbers_in_flight() const
{
  return sequence_numbers_in_flight_;
}

// How many consecutive retransmissions have happened?
uint64_t TCPSender::consecutive_retransmissions() const
{
  return consecutive_retransmissions_;
}

void TCPSender::push( const TransmitFunction& transmit )
{
  uint64_t window_size = window_size_ == 0 ? 1 : window_size_;

  while ( sequence_numbers_in_flight_ < window_size ) {
    TCPSenderMessage msg;
    msg.seqno = Wrap32::wrap( next_seqno_absolute_, isn_ );

    // SYN?
    if ( next_seqno_absolute_ == 0 ) {
      msg.SYN = true;
    }

    // Payload
    // Calculate remaining window space
    uint64_t remaining_window = window_size - sequence_numbers_in_flight_;
    // If SYN is set, it takes 1 sequence number
    if ( msg.SYN ) {
      if ( remaining_window == 0 )
        break; // Should not happen if loop condition is correct but safe check
      remaining_window--;
    }

    // Read payload
    uint64_t payload_size = min( TCPConfig::MAX_PAYLOAD_SIZE, remaining_window );
    read( input_.reader(), payload_size, msg.payload );

    // FIN?
    // If stream has ended, we have space in window, and we haven't sent FIN yet
    // Note: next_seqno_absolute_ tracks what we have SENT.
    // If input is finished, we can verify if FIN is needed.
    // However, simplest check is: can we fit FIN?
    if ( !fin_sent_ && input_.reader().is_finished() && msg.payload.size() + ( msg.SYN ? 1 : 0 ) < window_size - sequence_numbers_in_flight_ ) {
      msg.FIN = true;
      fin_sent_ = true;
    }

    // Check if message takes up any sequence space
    if ( msg.sequence_length() == 0 ) {
      break;
    }

    if ( input_.has_error() ) {
      msg.RST = true;
    }

    // Send
    transmit( msg );

    // Update state
    if ( !timer_running_ ) {
      timer_running_ = true;
      timer_ms_ = 0;
    }

    outstanding_segments_.push_back( msg );
    sequence_numbers_in_flight_ += msg.sequence_length();
    next_seqno_absolute_ += msg.sequence_length();

    // If FIN sent, we are done sending new data
    if ( msg.FIN ) {
      break;
    }
  }
}

TCPSenderMessage TCPSender::make_empty_message() const
{
  TCPSenderMessage msg;
  msg.seqno = Wrap32::wrap( next_seqno_absolute_, isn_ );
  if ( input_.has_error() ) {
    msg.RST = true;
  }
  return msg;
}

void TCPSender::receive( const TCPReceiverMessage& msg )
{
  window_size_ = msg.window_size;

  if ( msg.RST ) {
    input_.writer().set_error();
  }

  if ( msg.ackno.has_value() ) {
    uint64_t abs_ackno = msg.ackno->unwrap( isn_, next_seqno_absolute_ );

    // Impossible ack (acking future data)
    if ( abs_ackno > next_seqno_absolute_ ) {
      return;
    }

    bool new_data_acked = false;
    while ( !outstanding_segments_.empty() ) {
      const auto& front_msg = outstanding_segments_.front();
      // uint64_t front_abs_seqno = front_msg.seqno.unwrap( isn_, next_seqno_absolute_ ); // Heuristic usually works but store absolute might be safer? No, unwrap with checkpoint is fine.
      // Better: we can calculate absolute seqno of front segment.
      // Or just keep it simpler: checking if fully acked.
      // We know the absolute sequence numbers are contiguous in the queue.
      // But unwrap needs a checkpoint. `next_seqno_absolute_` is a good checkpoint.
      
      uint64_t front_end_seqno = front_msg.seqno.unwrap( isn_, next_seqno_absolute_ ) + front_msg.sequence_length();
      
      if ( front_end_seqno <= abs_ackno ) {
        sequence_numbers_in_flight_ -= front_msg.sequence_length();
        outstanding_segments_.pop_front();
        new_data_acked = true;
      } else {
        break;
      }
    }

    if ( new_data_acked ) {
      current_RTO_ms_ = initial_RTO_ms_;
      consecutive_retransmissions_ = 0;
      timer_ms_ = 0;
      if ( !outstanding_segments_.empty() ) {
        timer_running_ = true;
      } else {
        timer_running_ = false;
      }
    }
  }
}

void TCPSender::tick( uint64_t ms_since_last_tick, const TransmitFunction& transmit )
{
  if ( timer_running_ ) {
    timer_ms_ += ms_since_last_tick;
    if ( timer_ms_ >= current_RTO_ms_ ) {
      if ( !outstanding_segments_.empty() ) {
        transmit( outstanding_segments_.front() );
        if ( window_size_ > 0 ) {
          consecutive_retransmissions_++;
          current_RTO_ms_ *= 2;
        }
        timer_ms_ = 0;
      } else {
        // Should not happen if timer is running correctly?
        timer_running_ = false;
      }
    }
  }
}
