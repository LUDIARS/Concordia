#include <portus/service_frame.hpp>
#include <cstring>
#include <cstdint>
// One unchunked frame per external API message. The caller owns a 4096 byte buffer.
extern "C" int frame(unsigned kind, unsigned id, int end, const char* data, unsigned len, char* out) noexcept {
    try {
        if(kind>7 || !id || id>65535 || len>4096) return -1;
        auto b=portus::encode_service_frame(static_cast<portus::ServiceFrameKind>(kind),id,{data,len},end!=0);
        if(!b || b->size()>4096) return -1;
        std::memcpy(out,b->data(),b->size());
        return int(b->size());
    } catch(...) { return -1; }
}
extern "C" int parse(const char* data,unsigned len, char* out) noexcept {
    if(len>4096) return -1;
    portus::ServiceFrameReader reader(4096);
    reader.append({data,len});
    auto f=reader.next();
    if(!f || reader.failed() || reader.buffered() || f->chunked || !f->request_id) return -1;
    out[0]=char(f->kind); out[1]=char(f->request_id>>8); out[2]=char(f->request_id);
    out[3]=f->end_stream;
    std::memcpy(out+4,f->body.data(),f->body.size());
    return int(f->body.size()+4);
}
