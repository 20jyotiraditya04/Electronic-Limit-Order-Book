#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>
#include <grpcpp/grpcpp.h>

#include "MatchingEngine.hpp"
#include "AccountManager.hpp"
#include "OrderEntryServer.hpp"
#include "WebSocketBroadcaster.hpp"
#include "RedisCacheClient.hpp"
#include "CpuAffinity.hpp"

namespace {
std::atomic<bool> g_running{true};

void handle_signal(int) {
    g_running.store(false, std::memory_order_release);
}
} // namespace

struct ServerContext {
    AccountManager* accounts;
    WebSocketBroadcaster* ws;
};

static void on_trade_callback(const TradeEvent& trade, void* ctx) {
    auto* server_ctx = static_cast<ServerContext*>(ctx);
    server_ctx->accounts->on_trade_settled(trade);

    // Broadcast trade print frame as JSON over WebSocket so UI/bots see live fills
    char msg[256];
    int len = std::snprintf(
        msg, sizeof(msg),
        R"({"type":"trade","match_id":%llu,"price":%u,"qty":%u,"taker_side":%u})",
        static_cast<unsigned long long>(trade.match_id),
        trade.price,
        trade.qty,
        static_cast<unsigned>(trade.taker_side)
    );
    if (len > 0) {
        server_ctx->ws->broadcast(std::string_view(msg, static_cast<size_t>(len)));
    }
}

static void on_lifecycle_callback(const OrderLifecycleEvent& ev, void* ctx) {
    auto* server_ctx = static_cast<ServerContext*>(ctx);
    if (ev.event_type == EventType::ORDER_CANCELLED) {
        server_ctx->accounts->on_order_cancelled(ev.order_id);
    }
}

int main() {
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    std::cout << "===================================================\n";
    std::cout << "   ELECTRONIC LIMIT ORDER BOOK — LIVE ARENA SERVER \n";
    std::cout << "===================================================\n";

    AccountManager accounts;
    CommandQueue cmd_queue(65536);
    WebSocketBroadcaster ws_server(8080);

    if (!ws_server.start()) {
        std::cerr << "[ERROR] Failed to start WebSocket server on port 8080\n";
        return 1;
    }
    std::cout << "[OK] WebSocket L2 & Trade Feed listening on ws://0.0.0.0:8080\n";

    // Optional Valkey/Redis snapshot cache (continues gracefully if daemon is stopped)
    RedisCacheClient redis_cache("127.0.0.1", 6379, "Valkey/Redis");
    bool redis_connected = redis_cache.connect_to_server();
    std::cout << (redis_connected
        ? "[OK] Connected to Valkey/Redis cache on 127.0.0.1:6379\n"
        : "[INFO] Valkey/Redis not running (continuing without external cache)\n");

    // Configure MatchingEngine ($1.00 to $1,000.00 in 1-cent ticks, 1M order capacity)
    MatchingEngine engine(100, 100000, 1, 1000000);
    std::mutex engine_mtx; // Protects L2 snapshot reads from the 100Hz publisher thread

    ServerContext callback_ctx{&accounts, &ws_server};
    engine.set_trade_callback(&on_trade_callback, &callback_ctx);
    engine.set_lifecycle_callback(&on_lifecycle_callback, &callback_ctx);

    // Thread 1: Hot Matching Engine Loop (Prioritized on Apple Silicon P-Core / Linux Core)
    std::thread engine_thread([&]() {
        CpuAffinity::pin_current_thread(2);
        EngineCommand cmd{};
        while (g_running.load(std::memory_order_acquire)) {
            if (cmd_queue.try_pop(cmd)) {
                std::lock_guard<std::mutex> lock(engine_mtx);
                if (cmd.type == EngineCommand::Type::ADD) {
                    if (!engine.add_order(cmd.order_id, cmd.price, cmd.qty, cmd.side)) {
                        accounts.rollback_reservation(cmd.order_id);
                    }
                } else {
                    engine.cancel_order(cmd.order_id);
                }
            } else {
                std::this_thread::yield();
            }
        }
    });

    // Thread 2: 20Hz L2 Order Book Snapshot Broadcaster
    std::thread publisher_thread([&]() {
        char l2_buf[1024];
        while (g_running.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            if (ws_server.client_count() == 0 && !redis_connected) continue;

            L2snapshot<10> snap;
            {
                std::lock_guard<std::mutex> lock(engine_mtx);
                snap = engine.get_l2_snapshot<10>();
            }

            size_t len = snap.serialize_to_buffer(l2_buf, sizeof(l2_buf));
            std::string_view payload(l2_buf, len);

            if (redis_connected) {
                redis_cache.set("ELOB_L2_DEPTH", payload);
            }
            if (ws_server.client_count() > 0) {
                ws_server.broadcast(payload);
            }
        }
    });

    // Main Thread: gRPC OrderEntry Server
    std::string grpc_addr("0.0.0.0:50051");
    OrderEntryServiceImpl service(accounts, cmd_queue);
    grpc::ServerBuilder builder;
    builder.AddListeningPort(grpc_addr, grpc::InsecureServerCredentials());
    builder.RegisterService(&service);

    std::unique_ptr<grpc::Server> grpc_server(builder.BuildAndStart());
    std::cout << "[OK] gRPC OrderEntry Server listening on " << grpc_addr << "\n";
    std::cout << ">>> Arena is LIVE. Press Ctrl+C to shut down cleanly. <<<\n";

    while (g_running.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    std::cout << "\nShutting down ELOB Arena Server...\n";
    grpc_server->Shutdown();
    engine_thread.join();
    publisher_thread.join();
    ws_server.stop();
    if (redis_connected) redis_cache.disconnect();
    return 0;
}