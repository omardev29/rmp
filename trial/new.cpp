#ifdef TRY_EXPECTED
#include <expected>
#include <string>
std::expected<int, std::string> load(bool ok) { if (ok) return 3; return std::unexpected("no"); }
int main() { return load(true).value_or(0) + (load(false) ? 1 : 0); }
#endif
#ifdef TRY_MONADIC
#include <expected>
int main() { return std::expected<int,int>(3).transform([](int a) { return a; }).and_then([](int a) { return std::expected<int,int>(a); }).value(); }
#endif
#ifdef TRY_THIS
struct A { int v; template <class S> auto &&get(this S &&s) { return s.v; } };
int main() { A a{ 1 }; return a.get(); }
#endif
#ifdef TRY_PRINT
#include <print>
int main() { std::println("a {}", 1); }
#endif
#ifdef TRY_MDSPAN
#include <mdspan>
int main() { int a[4]{}; std::mdspan m(a, 2, 2); return m[1, 1]; }
#endif
