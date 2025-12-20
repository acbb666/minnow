#include "address.hh"
#include "helpers.hh"
#include "network_interface.hh"
#include "socket.hh"
#include "tcp_minnow_socket.hh"
#include "tcp_minnow_socket_impl.hh"
#include "tcp_over_ip.hh"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace std;

namespace {

EthernetAddress random_host_ethernet_address()
{
  EthernetAddress addr;
  for ( auto& byte : addr ) {
    byte = random_device()();
  }
  addr.at( 0 ) |= 0x02;
  addr.at( 0 ) &= 0xfe;
  return addr;
}

inline uint64_t timestamp_ms()
{
  static_assert( std::is_same_v<chrono::steady_clock::duration, std::chrono::nanoseconds> );
  return chrono::steady_clock::now().time_since_epoch().count() / 1000000;
}

class TCP_over_IP_over_Ethernet_over_UDP_Adapter : public TCPOverIPv4Adapter
{
public:
  TCP_over_IP_over_Ethernet_over_UDP_Adapter( const Address& physical_src,
                                              const Address& virtual_src,
                                              const Address& next_hop )
    : interface_( "TCP over IP over Ethernet over UDP", output_, random_host_ethernet_address(), virtual_src )
    , next_hop_( next_hop )
  {
    output_->socket_.bind( physical_src );
  }

  optional<TCPMessage> read()
  {
    tick_network_interface();
    if ( not interface_.datagrams_received().empty() ) {
      throw runtime_error( "internal error: read() called, but interface already has datagrams ready" );
    }
    incoming_datagram_.resize( 4 );
    incoming_datagram_.at( 0 ).resize( EthernetHeader::LENGTH );
    incoming_datagram_.at( 1 ).resize( IPv4Header::LENGTH );
    incoming_datagram_.at( 2 ).resize( TCPSegment::HEADER_LENGTH );
    Address incoming_address;
    output_->socket_.recv( incoming_address, incoming_datagram_ );
    EthernetFrame frame;
    if ( not parse( frame, move( incoming_datagram_ ) ) ) {
      return {};
    }
    if ( not output_->is_connected() ) {
      connect( incoming_address );
    }
    interface_.recv_frame( move( frame ) );
    if ( interface_.datagrams_received().empty() ) {
      return {};
    }
    InternetDatagram dgram = move( interface_.datagrams_received().front() );
    interface_.datagrams_received().pop();
    if ( not interface_.datagrams_received().empty() ) {
      throw runtime_error( "internal error: NetworkInterface unexpectedly has multiple datagrams ready" );
    }
    return unwrap_tcp_in_ip( move( dgram ) );
  }

  void write( const TCPMessage& msg )
  {
    tick_network_interface();
    interface_.send_datagram( wrap_tcp_in_ip( msg ), next_hop_ );
  }

  void connect( const Address& physical_dest ) { output_->connect( physical_dest ); }
  void tick( const size_t ms_since_last_tick ) { interface_.tick( ms_since_last_tick ); }
  FileDescriptor& fd() { return output_->socket_; }

private:
  struct Ethernet_over_UDP : public NetworkInterface::OutputPort
  {
    UDPSocket socket_ {};
    optional<Address> physical_dest_ {};
    bool is_connected() const { return physical_dest_.has_value(); }
    void connect( const Address& physical_dest )
    {
      cerr << "DEBUG: Initiating physical tunnel to " << physical_dest.to_string() << ".\n";
      physical_dest_.emplace( physical_dest );
    }
    void transmit( const NetworkInterface& n [[maybe_unused]], const EthernetFrame& x ) override
    {
      if ( not is_connected() ) {
        throw runtime_error( "attempt to transmit on unconnected Ethernet-over-UDP port" );
      }
      socket_.send( serialize( x ), physical_dest_ );
    }
  };

  void tick_network_interface()
  {
    const size_t new_tick = timestamp_ms();
    if ( new_tick > last_tick_ ) {
      const size_t ms_since_last_tick = new_tick - last_tick_;
      interface_.tick( ms_since_last_tick * 5 );
    }
    last_tick_ = new_tick;
  }

  shared_ptr<Ethernet_over_UDP> output_ = make_shared<Ethernet_over_UDP>();
  NetworkInterface interface_;
  Address next_hop_;
  vector<string> incoming_datagram_ {};
  size_t last_tick_ = timestamp_ms();
};

class TCP_over_IP_over_Ethernet_over_UDP_Socket : public TCPMinnowSocket<TCP_over_IP_over_Ethernet_over_UDP_Adapter>
{
  using ParentType = TCPMinnowSocket<TCP_over_IP_over_Ethernet_over_UDP_Adapter>;

public:
  TCP_over_IP_over_Ethernet_over_UDP_Socket( const Address& physical_src,
                                             const Address& virtual_src,
                                             const Address& next_hop )
    : TCPMinnowSocket<TCP_over_IP_over_Ethernet_over_UDP_Adapter>( { physical_src, virtual_src, next_hop } )
    , virtual_src_( virtual_src )
  {}

  void connect( const Address& physical_dest, const Address& virtual_dest )
  {
    _datagram_adapter.connect( physical_dest );
    FdAdapterConfig multiplexer_config;
    virtual_src_ = Address { virtual_src_.ip(), static_cast<uint16_t>( random_device()() ) };
    cerr << "DEBUG: Connecting from " << virtual_src_.to_string() << "...\n";
    multiplexer_config.source = virtual_src_;
    multiplexer_config.destination = virtual_dest;
    ParentType::connect( {}, multiplexer_config );
  }

  void bind( const Address& virtual_src )
  {
    if ( virtual_src.ip() != virtual_src_.ip() and virtual_src.ip() != "0.0.0.0" ) {
      throw runtime_error( "Cannot bind to " + virtual_src.to_string() );
    }
    virtual_src_ = Address { virtual_src_.ip(), virtual_src.port() };
  }

  void listen_and_accept()
  {
    FdAdapterConfig multiplexer_config;
    multiplexer_config.source = virtual_src_;
    ParentType::listen_and_accept( {}, multiplexer_config );
  }

private:
  Address virtual_src_;
};

Address parse_ip_port( const string& ip_port )
{
  const auto idx = ip_port.find_first_of( ':' );
  if ( idx == string_view::npos ) {
    throw runtime_error( "could not parse IP:port from \"" + ip_port + "\"" );
  }
  return { ip_port.substr( 0, idx ), ip_port.substr( idx + 1 ) };
}

// -------------------------------------------------------------------------
// PARAMETER SERVER LOGIC
// -------------------------------------------------------------------------

// Simple model: 10 floats
const int MODEL_SIZE = 10;
vector<float> model_weights(MODEL_SIZE, 0.1f); // Initialize with 0.1

void process_training_connection( TCP_over_IP_over_Ethernet_over_UDP_Socket& sock )
{
  cerr << "PS: Worker connected. Waiting for gradients...\n";
  
  string buffer;
  // Simple protocol: Wait for "GRADIENT A B C D ..." string
  
  while ( true ) {
    string received;
    sock.read( received );
    buffer += received;
    
    // Check for newline delimiter
    size_t pos = buffer.find( '\n' );
    if ( pos != string::npos ) {
      string msg = buffer.substr( 0, pos );
      buffer = buffer.substr( pos + 1 );
      
      if ( msg.substr(0, 5) == "GRAD " ) {
        // Parse Gradients
        stringstream ss( msg.substr( 5 ) );
        float val;
        cerr << "PS: Received Gradients: ";
        for ( int i = 0; i < MODEL_SIZE; ++i ) {
           if ( ss >> val ) {
             model_weights[i] -= (val * 0.01f); // Update weights (SGD with LR=0.01)
             cerr << val << " ";
           }
        }
        cerr << "\nPS: Weights Updated.\n";
        
        // Send back new weights
        stringstream out_ss;
        out_ss << "WEIGHTS ";
        for ( float w : model_weights ) out_ss << w << " ";
        out_ss << "\n";
        sock.write( out_ss.str() );
        cerr << "PS: Sent updated weights.\n";
        break; // One step per connection for simplicity
      }
    }
    
    if ( sock.eof() ) break;
  }
}

void be_server( const string& physical_src_port, const string& virtual_default_router, const string& virtual_src )
{
  const Address virtual_src_addr { parse_ip_port( virtual_src ) };
  TCP_over_IP_over_Ethernet_over_UDP_Socket sock {
    Address { "0", physical_src_port }, virtual_src_addr, Address { virtual_default_router } };

  sock.bind( virtual_src_addr );

  // Infinite loop to accept workers sequentially
  while (true) {
    cerr << "PS: Listening for next worker...\n";
    sock.listen_and_accept();
    process_training_connection( sock );
    sock.close(); // Close to reset for next accept? 
    // Actually TCPMinnowSocket design in check7 might rely on destruction closure. 
    // Re-creating sock implies rebinding physical port which is bad for UDP.
    // The current TCPMinnowSocket implementation is one-shot. 
    // For this simple demo, we will accept ONE connection then exit, 
    // OR we need to loop inside listen_and_accept logic if exposed.
    // Given usage of `sock.listen_and_accept()` which blocks until handshake, 
    // and `sock` represents *the* connection.
    // We will just handle one worker session per process execution for simplicity, 
    // or rely on a restart script.
    break; 
  }
  sock.wait_until_closed();
}

} // namespace

int main( int argc, char* argv[] )
{
  try {
    if ( argc <= 0 ) abort();
    auto args = span( argv, argc );
    if ( args.size() == 4 ) {
       be_server( args[1], args[2], args[3] );
    } else {
       cerr << "Usage: parameter_server <physical src port> <virtual default router> <virtual local addr:port>\n";
       return EXIT_FAILURE;
    }
  } catch ( const exception& e ) {
    cerr << e.what() << "\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
