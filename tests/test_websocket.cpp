#include <iostream>
#include <cassert>
#include <cstring>
#include <thread>
#include <chrono>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "MatchingEngine.hpp"
#include "L2Snapshot.hpp"
#include "WebSocketBroadcaster.hpp"

int main() {
    std::cout << "===================================================\n";
    std::cout << "   SUB-PHASE 4B: WEBSOCKET L2 FEED BROADCASTER     \n";
    std::cout << "===================================================\n";

    WebSocketBroadcaster ws_server(8080);
    assert(ws_server.start());
    std::cout << "--> WebSocket L2 Server listening on ws://127.0.0.1:8080\n";

    // Connect a test WebSocket client
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    assert(sock >= 0);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8080);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    assert(connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);

    // Send RFC 6455 HTTP Upgrade request
    std::string handshake =
        "GET /l2 HTTP/1.1\r\n"
        "Host: 127.0.0.1:8080\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    send(sock, handshake.data(), handshake.size(), 0);

    char hs_resp[512];
    ssize_t hs_len = recv(sock, hs_resp, sizeof(hs_resp) - 1, 0);
    assert(hs_len > 0);
    hs_resp[hs_len] = '\0';
    assert(std::string_view(hs_resp, hs_len).find("101 Switching Protocols") != std::string_view::npos);
    std::cout << "--> Client Handshake Verified (101 Switching Protocols)\n";

    // Populate MatchingEngine and extract L2Snapshot
    MatchingEngine engine(10000, 10500, 1, 10000);
    engine.add_order(1, 10045, 50, 0); // Bid
    engine.add_order(2, 10050, 75, 1); // Ask

    L2snapshot<5> snap = engine.get_l2_snapshot<5>();
    char buf[256];
    size_t len = snap.serialize_to_buffer(buf, sizeof(buf));
    std::string_view expected_payload(buf, len);

    // Broadcast L2 snapshot to connected subscribers
    size_t sent_clients = ws_server.broadcast(expected_payload);
    assert(sent_clients == 1);

    // Read RFC 6455 frame on client side
    uint8_t frame_buf[512];
    ssize_t frame_len = recv(sock, frame_buf, sizeof(frame_buf), 0);
    assert(frame_len > 2);
    assert(frame_buf[0] == 0x81); // FIN + Text frame
    uint8_t payload_len = frame_buf[1] & 0x7F;
    std::string_view received_payload(reinterpret_cast<char*>(&frame_buf[2]), payload_len);

    std::cout << "--> Received L2 Feed Frame: " << received_payload << "\n";
    assert(received_payload == expected_payload);

    close(sock);
    ws_server.stop();
    std::cout << "\n>>> SUB-PHASE 4B VERIFIED: WEBSOCKET L2 BROADCASTER PASSED! <<<\n";
    return 0;
}