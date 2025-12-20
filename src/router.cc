#include "router.hh"
#include "debug.hh"

#include <iostream>
#include <limits>

using namespace std;

// route_prefix: The "up-to-32-bit" IPv4 address prefix to match the datagram's destination address against
// prefix_length: For this route to be applicable, how many high-order (most-significant) bits of
//    the route_prefix will need to match the corresponding bits of the datagram's destination address?
// next_hop: The IP address of the next hop. Will be empty if the network is directly attached to the router (in
//    which case, the next hop address should be the datagram's final destination).
// interface_num: The index of the interface to send the datagram out on.
void Router::add_route( const uint32_t route_prefix,
                        const uint8_t prefix_length,
                        const optional<Address> next_hop,
                        const size_t interface_num )
{
  cerr << "DEBUG: adding route " << Address::from_ipv4_numeric( route_prefix ).ip() << "/"
       << static_cast<int>( prefix_length ) << " => " << ( next_hop.has_value() ? next_hop->ip() : "(direct)" )
       << " on interface " << interface_num << "\n";

  TrieNode* current = root_.get();
  for ( size_t i = 0; i < prefix_length; ++i ) {
    // Determine the i-th bit from the left (most significant first)
    // 31 - i gives the shift amount for the bit.
    const uint8_t bit = ( route_prefix >> ( 31 - i ) ) & 1;

    if ( !current->children[bit] ) {
      current->children[bit] = make_unique<TrieNode>();
    }
    current = current->children[bit].get();
  }
  
  // We reached the node representing this prefix. Store/Overwrite the route.
  current->route_entry = { route_prefix, prefix_length, next_hop, interface_num };
}

// Go through all the interfaces, and route every incoming datagram to its proper outgoing interface.
void Router::route()
{
  for ( auto& interface : interfaces_ ) {
    auto& queue = interface->datagrams_received();
    while ( !queue.empty() ) {
      auto dgram = queue.front();
      queue.pop();

      if ( dgram.header.ttl <= 1 ) {
        continue;
      }
      dgram.header.ttl--;
      dgram.header.compute_checksum();

    // Trie-based Longest Prefix Match
      optional<Route> best_route;
      TrieNode* current = root_.get();

      // Check for default route (/0) at root
      if ( current->route_entry.has_value() ) {
        best_route = current->route_entry;
      }

      // Traverse down the bits of the destination address
      for ( int i = 31; i >= 0; --i ) {
        const uint8_t bit = ( dgram.header.dst >> i ) & 1;

        if ( current->children[bit] ) {
          current = current->children[bit].get();
          if ( current->route_entry.has_value() ) {
            best_route = current->route_entry;
          }
        } else {
          break; // No match for this bit, cannot go deeper
        }
      }

      if ( best_route.has_value() ) {
        interfaces_[best_route->interface_num]->send_datagram(
          dgram, best_route->next_hop.value_or( Address::from_ipv4_numeric( dgram.header.dst ) ) );
      }
    }
  }
}
