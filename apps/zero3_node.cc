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
#include <thread>
#include <mutex>
#include <random>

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

// ------------------------------------------------------------------
// TCP Stack Boilerplate (Same as tcp_eth_udp.cc)
// ------------------------------------------------------------------

class TCP_over_IP_over_Ethernet_over_UDP_Adapter : public TCPOverIPv4Adapter
{
public:
  TCP_over_IP_over_Ethernet_over_UDP_Adapter( const Address& physical_src,
                                              const Address& virtual_src,
                                              const Address& next_hop )
    : interface_( "TCP over IP over Ethernet over UDP", output_, random_host_ethernet_address(), virtual_src )
    , next_hop_( next_hop )
  {
    // The bind happens in the OutputPort constructor in a way, or we bind here.
    // Wait, reusing shared port?
    // If we use threads, we must be careful about port reuse if they were separate sockets.
    // In this app, "Server" and "Client" will likely need DIFFERENT virtual ports?
    // Or simpler: The process binds ONE physical UDP port.
    // But then how do we demultiplex incoming packets to Server Thread vs Client Thread?
    // TCP does demultiplexing by (SrcIP, SrcPort, DstIP, DstPort).
    // Our Adapter owns ONE UDPSocket.
    // If we have TWO TCPMinnowSockets (one listening, one connecting) sharing the same Adapter/Interface...
    // The current Adapter design owns the UDP socket and does the read().
    // We cannot easily share one Adapter between two TCPMinnowSockets in different threads without a complex mux.
    
    // Simplification for Simulator:
    // ZeRO-3 Node uses TWO Physical Ports.
    // Port A (Phys: X): Server. Listens for incoming.
    // Port B (Phys: Y): Client. Outgoing connections.
    // This maps to physical reality of different streams often having different ports or separate NIC queues.
    output_->socket_.bind( physical_src );
  }

  optional<TCPMessage> read()
  {
    tick_network_interface();
    if ( not interface_.datagrams_received().empty() ) {
        // If pre-queued
    } else {
        // Poll UDP
        incoming_datagram_.resize( 4 );
        incoming_datagram_.at( 0 ).resize( EthernetHeader::LENGTH );
        incoming_datagram_.at( 1 ).resize( IPv4Header::LENGTH );
        incoming_datagram_.at( 2 ).resize( TCPSegment::HEADER_LENGTH );
        Address incoming_address;
        
        // This recv is blocking. In a threaded environment, this is fine for the thread owning this adapter.
        output_->socket_.recv( incoming_address, incoming_datagram_ );
        
        EthernetFrame frame;
        if ( parse( frame, move( incoming_datagram_ ) ) ) {
           if ( not output_->is_connected() ) {
               connect( incoming_address );
           }
           interface_.recv_frame( move( frame ) );
        }
    }

    if ( interface_.datagrams_received().empty() ) {
      return {};
    }
    InternetDatagram dgram = move( interface_.datagrams_received().front() );
    interface_.datagrams_received().pop();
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
      physical_dest_.emplace( physical_dest );
    }
    void transmit( const NetworkInterface& n [[maybe_unused]], const EthernetFrame& x ) override
    {
      if ( is_connected() ) socket_.send( serialize( x ), physical_dest_ );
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
    // Client uses random ephemeral port
    virtual_src_ = Address { virtual_src_.ip(), static_cast<uint16_t>( random_device()() ) }; 
    multiplexer_config.source = virtual_src_;
    multiplexer_config.destination = virtual_dest;
    ParentType::connect( {}, multiplexer_config );
  }

  void bind( const Address& virtual_src )
  {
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
  if ( idx == string_view::npos ) throw runtime_error( "parse err" );
  return { ip_port.substr( 0, idx ), ip_port.substr( idx + 1 ) };
}

// ------------------------------------------------------------------
// ZeRO-3 Logic
// ------------------------------------------------------------------

// Shared Model Storage (Owned Shard)
const int SHARD_SIZE = 5;
vector<float> my_shard(SHARD_SIZE, 0.5f); // Initial weights
mutex shard_mutex;

int my_node_id = 0;

void server_loop( string phys_port, string gateway, string my_virt_ip_port ) 
{
    // The Server Socket listens for peers coming to FETCH weights or PUSH grads
    Address virt_addr = parse_ip_port(my_virt_ip_port);
    cerr << "Server (Node " << my_node_id << "): Listening on " << my_virt_ip_port << " (Phys " << phys_port << ")\n";

    while (true) {
        TCP_over_IP_over_Ethernet_over_UDP_Socket sock( Address("0", phys_port), virt_addr, Address(gateway) );
        sock.bind(virt_addr);
        sock.listen_and_accept();
        cerr << "Server: Peer connected. Processing request...\n";
        
        // Read Request
        string buffer;
        while(true) {
            string recv_str;
            sock.read(recv_str);
            buffer += recv_str;
            size_t pos = buffer.find('\n');
            if (pos != string::npos) {
                string msg = buffer.substr(0, pos);
                
                if (msg == "FETCH_REQ") {
                    cerr << "Server: Received FETCH_REQ. Sending shard...\n";
                    stringstream ss;
                    ss << "WEIGHTS ";
                    {
                        lock_guard<mutex> lock(shard_mutex);
                        for(float f : my_shard) ss << f << " ";
                    }
                    ss << "\n";
                    sock.write(ss.str());
                } else if (msg.substr(0, 5) == "PUSH ") {
                    cerr << "Server: Received PUSH_GRAD. Updating shard...\n";
                    stringstream ss(msg.substr(5));
                    float grad;
                    {
                        lock_guard<mutex> lock(shard_mutex);
                        for(int i=0; i<SHARD_SIZE; ++i) {
                            if(ss >> grad) my_shard[i] -= (grad * 0.01f);
                        }
                    }
                    sock.write("ACK\n");
                }
                break; // Interaction done
            }
            if (sock.eof()) break;
        }
        sock.close();
    }
}

void client_loop( string phys_port, string router_phys_addr, string gateway, string my_ip, string peer_ip_port )
{
    // Deliberate delay to let server start
    this_thread::sleep_for(chrono::seconds(2));
    
    Address peer_addr = parse_ip_port(peer_ip_port);
    Address my_virt_src(my_ip, 0); // Port 0 = random
    
    cerr << "Client (Node " << my_node_id << "): Starting training loop...\n";

    // Step 1: FETCH Phase (Get peer's weights)
    {
        TCP_over_IP_over_Ethernet_over_UDP_Socket sock( Address("0", phys_port), my_virt_src, Address(gateway) );
        sock.connect( parse_ip_port(router_phys_addr), peer_addr );
        
        sock.write("FETCH_REQ\n");
        
        // Read response
        string buffer;
        while(true) {
            string s; sock.read(s); buffer += s;
            if (buffer.find('\n') != string::npos) break;
            if (sock.eof()) break;
        }
        cerr << "Client: Fetched remote weights: " << buffer.substr(0, 30) << "...\n";
        sock.close(); 
        sock.wait_until_closed();
    }

    // Step 2: Compute Phase (Simulate)
    cerr << "Client: Computing Forward/Backward pass (High Memory Usage)...\n";
    this_thread::sleep_for(chrono::seconds(1));
    cerr << "Client: Discarding fetched weights to save memory.\n";

    // Step 3: PUSH Phase (Send gradients for peer's shard)
    {
        // Re-create socket for new connection (Ephemeral port changes)
        // Creating a new socket object is the cleanest way in this blocking arch
        TCP_over_IP_over_Ethernet_over_UDP_Socket sock( Address("0", phys_port), my_virt_src, Address(gateway) );
        sock.connect( parse_ip_port(router_phys_addr), peer_addr );
        
        stringstream ss;
        ss << "PUSH ";
        for(int i=0; i<SHARD_SIZE; ++i) ss << "-0.1 "; // Dummy gradient
        ss << "\n";
        
        sock.write(ss.str());
        
        // Wait for ACK
        string buffer;
        while(true) {
            string s; sock.read(s); buffer += s;
            if (buffer.find("ACK") != string::npos) break;
            if (sock.eof()) break;
        }
        cerr << "Client: Pushed gradients to peer. Received ACK.\n";
        sock.close();
        sock.wait_until_closed();
    }
}

} // namespace

int main( int argc, char* argv[] )
{
  // Usage: zero3_node <id> <srv_phys> <cli_phys> <router_phys> <gateway> <srv_ip> <cli_ip> <peer_ip:port>
  
  if (argc != 9) {
      cerr << "Usage: zero3_node <id> <srv_ph> <cli_ph> <rt_ph> <gw> <srv_ip> <cli_ip> <peer>\n";
      return 1;
  }
  
  my_node_id = stoi(argv[1]);
  string srv_phys = argv[2];
  string cli_phys = argv[3];
  string router_phys = argv[4];
  string gateway = argv[5];
  string srv_ip = argv[6];
  string cli_ip = argv[7];
  string peer_ip_port = argv[8];

  string my_bind_addr = srv_ip + ":80";
  thread server(server_loop, srv_phys, gateway, my_bind_addr);
  
  client_loop(cli_phys, router_phys, gateway, cli_ip, peer_ip_port);
  
  server.join(); // In reality, we'd detach or wait for signal
  return 0;
}
