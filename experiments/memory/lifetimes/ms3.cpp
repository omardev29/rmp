#include <string>
#include <string_view>
#define LB [[msvc::lifetimebound]]
struct A { std::string s; std::string_view f(std::string_view fb LB) const { return s.empty() ? fb : std::string_view(s); } };
struct B { std::string s; std::string_view f(std::string_view fb) const LB { return s.empty() ? fb : std::string_view(s); } };
struct C { std::string s; const std::string &f(const std::string &fb LB) const LB { return s.empty() ? fb : s; } };
std::size_t a(const A &x) { std::string_view v = x.f("lit"); return v.size(); }                 // 7 fine
std::size_t b(const B &x) { std::string_view v = x.f("lit"); return v.size(); }                 // 8 fine
std::size_t a2(const A &x) { std::string k = "k"; std::string_view v = x.f(k); return v.size(); }   // 9 fine
std::size_t c(const C &x) { std::string k = "k"; const std::string &v = x.f(k); return v.size(); }  // 10 fine
std::size_t c2(const C &x) { const std::string &v = x.f("lit"); return v.size(); }                 // 11 bad
