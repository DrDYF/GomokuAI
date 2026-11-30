#include "Json.h"
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace neural::json {
namespace {
struct Parser {
    std::string_view s;
    std::size_t i=0;
    std::string error;
    void ws() { while(i<s.size() && (s[i]==' '||s[i]=='\t'||s[i]=='\n'||s[i]=='\r')) ++i; }
    bool fail(const char* msg) { if(error.empty()) error=std::string(msg)+" @"+std::to_string(i); return false; }
    bool lit(std::string_view w) {
        if(s.substr(i,w.size())!=w) return fail("非法字面量");
        i+=w.size();
        return true;
    }
    void utf8(std::string& out,unsigned cp) {
        if(cp<0x80) out.push_back(char(cp));
        else if(cp<0x800) { out.push_back(char(0xC0|(cp>>6))); out.push_back(char(0x80|(cp&63))); }
        else if(cp<0x10000) { out.push_back(char(0xE0|(cp>>12))); out.push_back(char(0x80|((cp>>6)&63)));
                              out.push_back(char(0x80|(cp&63))); }
        else { out.push_back(char(0xF0|(cp>>18))); out.push_back(char(0x80|((cp>>12)&63)));
               out.push_back(char(0x80|((cp>>6)&63))); out.push_back(char(0x80|(cp&63))); }
    }
    bool hex4(unsigned& v) {
        if(i+4>s.size()) return fail("转义不完整");
        v=0;
        for(int k=0;k<4;++k) {
            const char c=s[i++];
            v<<=4;
            if(c>='0'&&c<='9') v|=unsigned(c-'0');
            else if(c>='a'&&c<='f') v|=unsigned(c-'a'+10);
            else if(c>='A'&&c<='F') v|=unsigned(c-'A'+10);
            else return fail("非法十六进制转义");
        }
        return true;
    }
    bool str(std::string& out) {
        if(i>=s.size()||s[i]!='"') return fail("应为字符串");
        ++i;
        while(i<s.size()) {
            const char c=s[i++];
            if(c=='"') return true;
            if(static_cast<unsigned char>(c)<0x20) return fail("字符串含控制字符");
            if(c!='\\') { out.push_back(c); continue; }
            if(i>=s.size()) break;
            const char e=s[i++];
            switch(e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                unsigned cp;
                if(!hex4(cp)) return false;
                if(cp>=0xD800 && cp<0xDC00) {
                    unsigned lo;
                    if(s.substr(i,2)!="\\u") return fail("代理对不完整");
                    i+=2;
                    if(!hex4(lo) || lo<0xDC00 || lo>=0xE000) return fail("代理对非法");
                    cp=0x10000+((cp-0xD800)<<10)+(lo-0xDC00);
                } else if(cp>=0xDC00 && cp<0xE000) return fail("孤立低代理");
                utf8(out,cp);
                break;
            }
            default: return fail("非法转义");
            }
        }
        return fail("字符串未结束");
    }
    bool num(double& out) {
        const std::size_t start=i;
        if(i<s.size()&&s[i]=='-') ++i;
        if(i>=s.size()) return fail("数字不完整");
        if(s[i]=='0') ++i;
        else if(s[i]>='1'&&s[i]<='9') while(i<s.size()&&s[i]>='0'&&s[i]<='9') ++i;
        else return fail("非法数字");
        if(i<s.size()&&s[i]=='.') {
            ++i;
            if(i>=s.size()||s[i]<'0'||s[i]>'9') return fail("小数不完整");
            while(i<s.size()&&s[i]>='0'&&s[i]<='9') ++i;
        }
        if(i<s.size()&&(s[i]=='e'||s[i]=='E')) {
            ++i;
            if(i<s.size()&&(s[i]=='+'||s[i]=='-')) ++i;
            if(i>=s.size()||s[i]<'0'||s[i]>'9') return fail("指数不完整");
            while(i<s.size()&&s[i]>='0'&&s[i]<='9') ++i;
        }
        // MinGW 的 from_chars(double) 支持不稳定，用 strtod 并在 C 区域下解析副本。
        const std::string token(s.substr(start,i-start));
        char* end=nullptr;
        out=std::strtod(token.c_str(),&end);
        if(end!=token.c_str()+token.size() || !std::isfinite(out)) return fail("数字越界");
        return true;
    }
    bool value(Value& v,int depth) {
        if(depth>64) return fail("嵌套过深");
        ws();
        if(i>=s.size()) return fail("意外结尾");
        const char c=s[i];
        if(c=='{') {
            v.type=Value::Type::Object;
            ++i; ws();
            if(i<s.size()&&s[i]=='}') { ++i; return true; }
            for(;;) {
                ws();
                std::string key;
                if(!str(key)) return false;
                if(v.get(key)) return fail("重复键");
                ws();
                if(i>=s.size()||s[i]!=':') return fail("缺少冒号");
                ++i;
                Value child;
                if(!value(child,depth+1)) return false;
                v.fields.emplace_back(std::move(key),std::move(child));
                ws();
                if(i<s.size()&&s[i]==',') { ++i; continue; }
                if(i<s.size()&&s[i]=='}') { ++i; return true; }
                return fail("对象未结束");
            }
        }
        if(c=='[') {
            v.type=Value::Type::Array;
            ++i; ws();
            if(i<s.size()&&s[i]==']') { ++i; return true; }
            for(;;) {
                Value child;
                if(!value(child,depth+1)) return false;
                v.items.push_back(std::move(child));
                ws();
                if(i<s.size()&&s[i]==',') { ++i; continue; }
                if(i<s.size()&&s[i]==']') { ++i; return true; }
                return fail("数组未结束");
            }
        }
        if(c=='"') { v.type=Value::Type::String; return str(v.text); }
        if(c=='t') { v.type=Value::Type::Bool; v.boolean=true; return lit("true"); }
        if(c=='f') { v.type=Value::Type::Bool; return lit("false"); }
        if(c=='n') { v.type=Value::Type::Null; return lit("null"); }
        v.type=Value::Type::Number;
        return num(v.number);
    }
};
}

const Value* Value::get(std::string_view key) const {
    for(const auto& [k,v]:fields) if(k==key) return &v;
    return nullptr;
}

bool Value::isInt() const {
    return type==Type::Number && std::floor(number)==number && std::abs(number)<=9007199254740992.0;
}

bool parse(std::string_view input,Value& out,std::string& error) {
    Parser p{input};
    Value v;
    if(!p.value(v,0)) { error=p.error; return false; }
    p.ws();
    if(p.i!=input.size()) { error="尾随内容 @"+std::to_string(p.i); return false; }
    out=std::move(v);
    return true;
}

std::string quote(std::string_view text) {
    std::string out="\"";
    for(unsigned char c:text) {
        if(c=='"') out+="\\\"";
        else if(c=='\\') out+="\\\\";
        else if(c=='\n') out+="\\n";
        else if(c=='\r') out+="\\r";
        else if(c=='\t') out+="\\t";
        else if(c<0x20) { char b[8]; std::snprintf(b,sizeof(b),"\\u%04x",c); out+=b; }
        else out.push_back(char(c));
    }
    return out+"\"";
}

std::string number(double v) {
    char b[40];
    std::snprintf(b,sizeof(b),"%.17g",v);
    return b;
}
}
