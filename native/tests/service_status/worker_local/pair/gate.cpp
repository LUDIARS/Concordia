// C++23 admission only. No invocation authority. Host supplies a verified local pin.
#include <nlohmann/json.hpp>
using J=nlohmann::json;
extern "C" int admit(const char* pin, const char* message) noexcept {
    try {
        auto p=J::parse(pin), m=J::parse(message);
        if(!p.is_object() || !m.is_object() || m.size()!=p.size()+2) return 0;
        for(auto const& [key,value]:p.items())
            if(m.at(key).type()!=value.type() || m.at(key)!=value) return 0;
        auto run=m.at("runId").get<std::string>();
        if(run.size()!=32 || run.find_first_not_of("0123456789abcdef")!=std::string::npos) return 0;
        return m.at("idem")==run && p.at("cap")=="observe" && p.at("scope")=="status.read"
            && p.at("revision").is_number_unsigned() && p.at("revision")==1
            && p.at("workflow")=="fixture/status" && p.at("org")=="demo"
            && p.at("hash").get<std::string>().size()==64;
    } catch(...) {return 0;}
}
