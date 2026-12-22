#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <functional>
#include <utility>
#ifndef CAPTHIS
#define CAPTHIS [[clang::lifetime_capture_by(this)]]
#endif
struct Obj {
    std::function<void()> h;
    std::vector<std::string_view> names;
    const int *p = nullptr;
    template <class F> void by_ref(F &&fn CAPTHIS) { h = std::forward<F>(fn); }
    template <class F> void by_value(F fn CAPTHIS) { h = std::move(fn); }
    void func(std::function<void()> fn CAPTHIS) { h = std::move(fn); }
    void name(std::string_view n CAPTHIS) { names.push_back(n); }
    void ptr(const int *q CAPTHIS) { p = q; }
};
void use(Obj &);
void a1(Obj &o) { int score = 0; o.by_ref([&] { ++score; }); }     // line 21: score dies, o keeps it
void a2(Obj &o) { int score = 0; o.by_value([&] { ++score; }); }   // 22
void a3(Obj &o) { int score = 0; o.func([&] { ++score; }); }       // 23
void a4(Obj &o) { int score = 0; o.by_ref([score]() mutable { ++score; }); }   // 24: fine
void b1(Obj &o) { o.name(std::string("temp")); }                    // 25: a temporary
void b2(Obj &o) { std::string s = "local"; o.name(s); }              // 26: a local
void b3() { Obj o; { std::string s = "local"; o.name(s); } use(o); }   // 27: a local, o used after
void b4(Obj &o) { int i = 3; o.ptr(&i); }                            // 28
struct Scene { int score = 0; Obj o; void ready() { o.by_ref([this] { ++score; }); } };   // 29: fine
