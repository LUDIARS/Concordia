// Domain: web-access. Receiver-owned reservations, never run SQLite inside Ct::authorize.
#pragma once
#include "consented_operation.hpp"
#include <lapilli/crypto.hpp>
#include <sqlite3.h>
#include <mutex>
#include <stdexcept>
namespace concordia::web_sso::consented {
class Ledger {
    sqlite3* db_{};
    std::mutex serial_;
    struct Statement {
        sqlite3_stmt* s{};
        Statement(sqlite3* db,const char* sql) {
            if(sqlite3_prepare_v2(db,sql,-1,&s,nullptr)!=SQLITE_OK)throw std::runtime_error("prepare");
        }
        Statement(const Statement&)=delete;
        ~Statement(){sqlite3_finalize(s);}
        int bind(int n,I v){return sqlite3_bind_int64(s,n,v);}
        int bind(int n,const std::string& v){return sqlite3_bind_text(s,n,v.c_str(),int(v.size()),SQLITE_TRANSIENT);}
        template<class... T> int step(const T&... values){
            int n=0;
            if(!((bind(++n,values)==SQLITE_OK)&&...))throw std::runtime_error("bind");
            return sqlite3_step(s);
        }
        I value(int n)const{return sqlite3_column_int64(s,n);}
    };
    void exec(const char* sql){
        if(sqlite3_exec(db_,sql,nullptr,nullptr,nullptr)!=SQLITE_OK)throw std::runtime_error("ledger");
    }
    template<class... T> bool change(const char* sql,const T&... args){
        Statement st(db_,sql);
        return st.step(args...)==SQLITE_DONE && sqlite3_changes(db_)==1;
    }
    template<class Fn> bool tx(Fn f){
        std::lock_guard lock(serial_);
        try{
            exec("BEGIN IMMEDIATE");
            if(f()){exec("COMMIT"); return true;}
        }catch(...){}
        sqlite3_exec(db_,"ROLLBACK",nullptr,nullptr,nullptr);
        return false;
    }
    static std::string hash(const Json& v){return lapilli::crypto::sha256_hex(v.dump());}
    static std::string ref(const Json& p){return hash(p.at("intent").at("requestId"));}
public:
    // A deployment must provision a protected SQLite file explicitly. Never
    // recreate a missing ledger on the runtime path.
    explicit Ledger(const char* file,bool provision=false){
        try{
            if(sqlite3_open_v2(file,&db_,SQLITE_OPEN_READWRITE|SQLITE_OPEN_NOFOLLOW|
               (provision?SQLITE_OPEN_CREATE:0),nullptr)!=SQLITE_OK)throw std::runtime_error("open");
            sqlite3_busy_timeout(db_,3000);
            exec("PRAGMA foreign_keys=ON;PRAGMA synchronous=FULL;");
            if(provision)exec(
              "BEGIN IMMEDIATE;"
              "CREATE TABLE quota(id TEXT PRIMARY KEY,policy TEXT,epoch INTEGER,link TEXT,active INTEGER,"
              "uses INTEGER CHECK(uses>=0),micros INTEGER CHECK(micros>=0)) STRICT;"
              "CREATE TABLE jobs(req TEXT PRIMARY KEY,jti TEXT UNIQUE,attempt TEXT UNIQUE,"
              "id TEXT REFERENCES quota(id),proof TEXT,work INTEGER,held INTEGER,phase TEXT,"
              "actual INTEGER,receipt TEXT UNIQUE) STRICT;COMMIT;");
        }catch(...){if(db_)sqlite3_close(db_);throw;}
    }
    ~Ledger(){sqlite3_close(db_);}
    Ledger(const Ledger&)=delete;
    // current() must read fresh verified local state after obtaining the lock.
    // Larger receiver epochs fence prior connections without replenishing quota.
    template<class Live> bool reserve(const Operation& op,Live current) {
        return tx([&]{
            if(!op.permits(current()))return false;
            const auto& p=op.claims();
            const auto& c=p.at("consent"); const auto& i=p.at("intent"); const auto& b=p.at("binding");
            const auto key=hash(c.at("consentId")), policy=hash(c), link=hash(b);
            const I ep=b.at("generation"), cost=i.at("limitMicros"), uses=i.at("scope")=="nexus:delegate";
            const I cap=c.at("maxMicros"), maxUses=c.at("maxUses");
            // Only an approved first operation can open an account.
            if(!change("INSERT INTO quota VALUES(?,?,?,?,1,0,0) ON CONFLICT(id) DO UPDATE SET "
                       "epoch=excluded.epoch,link=excluded.link WHERE active=1 AND policy=excluded.policy "
                       "AND (epoch<excluded.epoch OR (epoch=excluded.epoch AND link=excluded.link))",
                       key,policy,ep,link))return false;
            if(!change("UPDATE quota SET uses=uses+?,micros=micros+? WHERE id=? AND uses<=? AND micros<=?",
                       uses,cost,key,maxUses-uses,cap-cost))return false;
            auto attempt=uses?hash(Json::array({c.at("recipient"),i.at("task"),i.at("run"),i.at("attempt")})):ref(p);
            return change("INSERT INTO jobs VALUES(?,?,?,?,?,?,?,'reserved',NULL,NULL)",ref(p),hash(p.at("jti")),
                          attempt,key,hash(p),uses,cost) && op.permits(current());
        });
    }
    template<class Live> bool dispatch(const Operation& op,Live current){
        return tx([&]{
            const auto& p=op.claims();
            return op.permits(current()) && change("UPDATE jobs SET phase='inflight' WHERE req=? AND proof=? "
                "AND phase='reserved' AND id IN (SELECT id FROM quota WHERE active=1 AND link=?)",
                ref(p),hash(p),hash(p.at("binding"))) && op.permits(current());
        });
    }
    // Only pre-send failures are refundable. Preserve replay tombstones.
    bool abort_unsent(const std::string& request){
        return tx([&]{
            auto key=hash(request);
            return change("UPDATE jobs SET phase='aborted' WHERE req=? AND phase='reserved'",key) &&
              change("UPDATE quota SET uses=uses-(SELECT work FROM jobs WHERE req=?),"
                     "micros=micros-(SELECT held FROM jobs WHERE req=?) WHERE id=(SELECT id FROM jobs WHERE req=?)",
                     key,key,key);
        });
    }
    // Internal authenticated receipt only. A lost ACK never frees a sent reservation.
    bool settle(const std::string& request,I actual,const std::string& receipt){
        if(!id(receipt) || actual<0 || actual>max_number)return false;
        return tx([&]{
            auto k=hash(request), r=hash(receipt);
            if(change("UPDATE jobs SET phase='done',actual=?,receipt=? WHERE req=? AND phase='inflight' AND held>=?",
                      actual,r,k,actual))
                return change("UPDATE quota SET micros=micros-(SELECT held-actual FROM jobs WHERE req=?) "
                              "WHERE id=(SELECT id FROM jobs WHERE req=?)",k,k);
            Statement s(db_,"SELECT 1 FROM jobs WHERE req=? AND phase='done' AND actual=? AND receipt=?");
            return s.step(k,actual,r)==SQLITE_ROW;
        });
    }
    bool revoke(const std::string& consent){
        return tx([&]{return change("INSERT INTO quota VALUES(?,'',0,'',0,0,0) "
            "ON CONFLICT(id) DO UPDATE SET active=0",hash(consent));});
    }
    // Receiver-internal recovery. Never authorize or retry a job by this query.
    enum class Phase { reserved, inflight, done, aborted };
    struct Status { Phase phase; I held; std::optional<I> actual; };
    std::optional<Status> status(const std::string& consent,const std::string& request){
        std::lock_guard lock(serial_);
        Statement st(db_,"SELECT CASE phase WHEN 'reserved' THEN 1 WHEN 'inflight' THEN 2 "
                         "WHEN 'done' THEN 3 WHEN 'aborted' THEN 4 ELSE 0 END,held,actual "
                         "FROM jobs WHERE id=? AND req=?");
        const int code=st.step(hash(consent),hash(request));
        if(code==SQLITE_DONE)return {};
        if(code!=SQLITE_ROW || st.value(0)<1 || st.value(0)>4)throw std::runtime_error("reconcile");
        Status result{static_cast<Phase>(st.value(0)-1),st.value(1),{}};
        if(result.phase==Phase::done)result.actual=st.value(2);
        return result;
    }
    std::pair<I,I> usage(const std::string& consent){
        std::lock_guard lock(serial_);
        Statement st(db_,"SELECT uses,micros FROM quota WHERE id=?");
        if(st.step(hash(consent))!=SQLITE_ROW)throw std::runtime_error("unknown consent");
        return {st.value(0),st.value(1)};
    }
};
}
