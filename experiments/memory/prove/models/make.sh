#!/usr/bin/env bash
# ESBMC 8.9's own models of <span> and <vector>, with the two members the framework calls and they lack. They are
# ESBMC's files, so they are fetched and changed here and never committed.
set -euo pipefail
cd "$(dirname "$0")"
for f in span vector; do
  curl -fsSL "https://raw.githubusercontent.com/esbmc/esbmc/v8.9/src/cpp/library/$f" | sed 's/#include "\([a-z_]*\)"/#include <\1>/' > "$f"
done
python3 - <<'P'
t = open('span').read()
a = '  constexpr span(const span &) noexcept = default;'
assert t.count(a) == 1
open('span', 'w').write(t.replace(a, '''  template <class R>
    requires(!std::is_same_v<std::remove_cv_t<std::remove_reference_t<R>>, span> &&
             requires(R &r) { static_cast<T *>(r.data()); r.size(); })
  constexpr span(R &&r) noexcept : data_(r.data()), size_(r.size())
  {
  }

''' + a))
t = open('vector').read()
k = t.rfind('\n\n', 0, t.rfind('\n', 0, t.index('assign(')))
open('vector', 'w').write(t[:k] + '''

  template <class It>
    requires(!std::is_integral_v<It> && !std::is_same_v<It, iterator>)
  void assign(It first, It last)
  {
    clear();
    for (; first != last; ++first) push_back(*first);
  }
''' + t[k:])
P
