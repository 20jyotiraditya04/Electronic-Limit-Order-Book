#include <iostream>
#include <thread>
#include <chrono>
#include <cassert>
#include <grpcpp/grpcpp.h>
#include "MatchingEngine.hpp"
#include "OrderEntryServer.hpp"

static size_t g_trades_executed = 0;

void on_grpc_trade(const TradeEvent& event, void* /*ctx*/) {
    ++g_trades_executed;
    std::cout << "[Trade Executed] MatchID=" << event.match_id
              << " Price=" << event.price
              << " Qty=" << event.qty << "\n";
}

int main() {
    std::cout << "===================================================\n";
    std::cout << "   SUB-PHASE 4A: gRPC ORDER ENTRY GATEWAY TEST     \n";
    std::cout << "===================================================\n";

    MatchingEngine engine(10000, 10500, 1, 10000);
    engine.set_trade_callback(on_grpc_trade);

    std::string server_address("127.0.0.1:50051");
    OrderEntryServiceImpl service(engine);

    grpc::ServerBuilder builder;
    builder.AddListeningPort(server_address, grpc::InsecureServerCredentials());
    builder.RegisterService(&service);

    std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
    std::cout << "--> gRPC OrderEntryServer listening on " << server_address << "\n";

    // Connect gRPC client stub
    auto channel = grpc::CreateChannel(server_address, grpc::InsecureChannelCredentials());
    std::unique_ptr<elob::OrderEntry::Stub> stub = elob::OrderEntry::NewStub(channel);

    // 1. Submit Resting SELL Order (ID: 101, Price: 10050, Qty: 100)
    {
        grpc::ClientContext ctx;
        elob::SubmitOrderRequest req;
        req.set_order_id(101);
        req.set_price(10050);
        req.set_qty(100);
        req.set_side(elob::Side::SELL);

        elob::SubmitOrderResponse resp;
        grpc::Status status = stub->SubmitOrder(&ctx, req, &resp);
        assert(status.ok() && resp.accepted());
    }

    // 2. Submit Aggressive BUY Order (ID: 202, Price: 10050, Qty: 40 -> Partial Fill)
    {
        grpc::ClientContext ctx;
        elob::SubmitOrderRequest req;
        req.set_order_id(202);
        req.set_price(10050);
        req.set_qty(40);
        req.set_side(elob::Side::BUY);

        elob::SubmitOrderResponse resp;
        grpc::Status status = stub->SubmitOrder(&ctx, req, &resp);
        assert(status.ok() && resp.accepted());
    }

    assert(g_trades_executed == 1);

    // 3. Cancel remaining 60 shares of Order 101
    {
        grpc::ClientContext ctx;
        elob::CancelOrderRequest req;
        req.set_order_id(101);

        elob::CancelOrderResponse resp;
        grpc::Status status = stub->CancelOrder(&ctx, req, &resp);
        assert(status.ok() && resp.cancelled());
    }

    server->Shutdown();
    std::cout << "\n>>> SUB-PHASE 4A VERIFIED: gRPC ORDER ENTRY PASSED! <<<\n";
    return 0;
}