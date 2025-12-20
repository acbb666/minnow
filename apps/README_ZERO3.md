# ZeRO-3 Distributed Training Simulation

This project simulates the **ZeRO-3 (Zero Redundancy Optimizer Stage 3)** data parallelism pattern.
Unlike standard Data Parallelism (Parameter Server), ZeRO-3 completely partitions the model states across GPUs.

## Key Feature: Simulation of Communication Overhead
In this simulation, we demonstrate the high communication cost of ZeRO-3:
1.  **FWD Pass**: Before computing Layer N, a node must **FETCH** the parameters from the owner node.
2.  **BWD Pass**: After computing gradients for Layer N, a node must **PUSH** the gradients to the owner node.

## Concept
-   **Node 0** owns Parameters [0-4].
-   **Node 1** owns Parameters [5-9].
-   Both nodes act as **Server** (serving their own shard) and **Client** (fetching remote shards) simultaneously.

## How to Run
1.  **Compile**: `cmake --build build`
2.  **Start the P2P Router**:
    ```bash
    ./build/apps/fun_router \
      interface:s0:10.0.0.1:9000:127.0.0.1:2000 \
      interface:c0:10.0.0.1:9001:127.0.0.1:2001 \
      interface:s1:10.0.0.1:9010:127.0.0.1:2010 \
      interface:c1:10.0.0.1:9011:127.0.0.1:2011 \
      route:10.0.0.10:32:s0 route:10.0.0.12:32:c0 \
      route:10.0.0.11:32:s1 route:10.0.0.13:32:c1 &
    ```
3.  **Start Node 0** (Server IP 10.0.0.10, Client IP 10.0.0.12):
    ```bash
    ./build/apps/zero3_node 0 2000 2001 127.0.0.1:9001 10.0.0.1 10.0.0.10 10.0.0.12 10.0.0.11:80 &
    ```
4.  **Start Node 1** (Server IP 10.0.0.11, Client IP 10.0.0.13):
    ```bash
    ./build/apps/zero3_node 1 2010 2011 127.0.0.1:9011 10.0.0.1 10.0.0.11 10.0.0.13 10.0.0.10:80
    ```

## Success Criteria
You will see logs indicating Peer-to-Peer parameter fetching:
```
Server (Node 0): Received FETCH_REQ. Sending shard...
Client (Node 1): Fetched remote weights: WEIGHTS 0.5 0.5...
```
This confirms that Node 1 successfully retrieved the model partition owned by Node 0 over the network just-in-time for computation.
