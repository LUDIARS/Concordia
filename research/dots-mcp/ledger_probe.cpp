// Test only. The API is the unmodified ANA LedgerStore of the pinned candidate.
#include "ana/ledger/sqlite_store.hpp"
#include <cassert>
#include <filesystem>
#include <iostream>

using namespace concordia::ana;
namespace {
constexpr auto feed = "lab-dots";
SqliteLedgerStore open_store(const char* file) {
    lapilli::sqlite::OpenOptions options;
    options.create = true;
    return SqliteLedgerStore(lapilli::sqlite::Database::open(file, options));
}
void record(LedgerTx& tx, const std::string& scope, const std::string& id) {
    auto key = scope + "-" + id;
    if (tx.owner(scope, id)) return;
    tx.save("lab-ready", key, {{"id",id}}, {.unique={{scope,id}},.lookup={}});
    tx.append({0,1,scope,"lab-ready",{{"id",id}}});
}
// Sender-side scope is fixed by the fixture. No run, route or action from the caller.
int next(LedgerStore& s, bool crash=false) {
    int count = 0;
    s.transact([&](LedgerTx& tx) {
        auto cursor = tx.load("lab-cursor",feed).value_or(Json{{"seq",0}}).at("seq").get<int64_t>();
        for (auto& h: tx.history(feed,cursor,2)) {
            assert(h.run == feed && h.kind == "lab-ready" && h.seq > cursor);
            assert(h.body.size()==1 && h.body.at("id")!="other");
            tx.save("lab-inbox", h.body.at("id").get<std::string>(), {{"seq",h.seq}}, {});
            cursor = h.seq;
            count++;
        }
        tx.save("lab-cursor",feed,{{"seq",cursor}}, {});
        if (crash) throw std::runtime_error("abort");
    });
    return count;
}
}
int main(int argc, char** argv) {
    if (argc!=2 || std::filesystem::exists(argv[1])) return 2;
    {
        auto db = open_store(argv[1]);
        db.transact([](LedgerTx& tx){
            record(tx,feed,"a"); record(tx,"lab-other","other");
            record(tx,feed,"a"); record(tx,feed,"b"); record(tx,feed,"c");
        });
        try {
            db.transact([](LedgerTx& tx){record(tx,feed,"abort");throw std::runtime_error("abort");});
        } catch(const std::runtime_error& e) {assert(std::string(e.what())=="abort");}
        try {next(db,true);} catch(const std::runtime_error& e) {assert(std::string(e.what())=="abort");}
        db.transact([](LedgerTx& tx){
            assert(!tx.load("lab-inbox","a") && !tx.load("lab-cursor",feed));
            assert(!tx.owner(feed,"abort"));
        });
        assert(next(db)==2);
    }
    auto db=open_store(argv[1]);
    assert(next(db)==1);
    assert(next(db)==0);
    db.transact([](LedgerTx& tx){assert(tx.recent("lab-inbox",10).size()==3);});
    std::cout<<"PASS ANA LedgerStore: rollback, scope, idempotency, cursor, reopen, paged catch-up (2+1+0)\n";
}
