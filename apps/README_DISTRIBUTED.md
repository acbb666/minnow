# 分布式训练模拟器 (Mini-AllReduce)

这个创意项目展示了如何使用 CS144 用户态网络协议栈来实现一个分布式深度学习训练架构。

## 组件介绍
1.  **参数服务器 (`parameter_server`)**:
    -   主机虚拟 IP: `20.0.0.2`
    -   角色: 维护模型的全局权重。接受来自 Worker（计算节点）的连接，聚合梯度（Gradients），应用随机梯度下降（SGD）更新，并广播新的权重。
2.  **GPU 计算节点 (`gpu_worker`)**:
    -   主机虚拟 IP: `10.0.0.2` (模拟位于不同的机架/集群)
    -   角色: 模拟计算梯度（生成随机浮点向量）并将结果推送给参数服务器（PS）。
3.  **路由器 (`fun_router`)**:
    -   连接 "参数服务器网络" (`20.0.0.0/8`) 和 "计算节点网络" (`10.0.0.0/8`)。
    -   模拟核心网络交换机的功能。

## 如何运行

1.  **编译项目**:
    ```bash
    cmake --build build
    ```

2.  **启动路由器** (在端口 9051 和 9081 之间建立桥接):
    ```bash
    ./build/apps/fun_router \
      interface:ps-net:20.0.0.1:9051:127.0.0.1:2051 \
      interface:worker-net:10.0.0.1:9081:127.0.0.1:2081 \
      route:20.0.0.0:8:ps-net \
      route:10.0.0.0:8:worker-net &
    ```

3.  **启动参数服务器** (绑定物理端口 2051, 虚拟地址 20.0.0.2):
    ```bash
    ./build/apps/parameter_server 2051 20.0.0.1 20.0.0.2:80 &
    ```

4.  **启动 GPU 计算节点** (绑定物理端口 2081, 连接到 PS):
    ```bash
    ./build/apps/gpu_worker 2081 127.0.0.1:9081 10.0.0.1 10.0.0.2 20.0.0.2:80
    ```

## 示例输出
**参数服务器 (PS) 日志:**
```
PS: Worker connected. Waiting for gradients... (计算节点已连接，等待梯度数据...)
PS: Received Gradients: -0.666654 0.671443 ... (接收到梯度)
PS: Weights Updated. (权重已更新)
PS: Sent updated weights. (已发送更新后的权重)
```

**计算节点 (Worker) 日志:**
```
Worker: Computing gradients... (正在计算梯度...)
Worker: Sent Gradients. (梯度已发送)
Worker: Received Updated Weights: 0.106667 0.0932856 ... (收到更新后的权重)
```
