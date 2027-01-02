# How many of src/rmp's RMP_INVARIANT sentences are inside each binary named.
import glob, re, sys
promises = set()
for path in glob.glob("src/rmp/**/*", recursive=True):
    if path.endswith((".cpp", ".h")) and not path.endswith("invariant.h"):
        text = open(path, encoding="utf-8").read()
        for m in re.finditer(r'RMP_INVARIANT\((?:(?!;\n).)*?((?:"[^"\n]*"\s*)+)\)\s*;', text, re.S):
            promises.add("".join(re.findall(r'"([^"\n]*)"', m.group(1))))
print(len(promises), "promises in the source")
for path in sys.argv[1:]:
    data = open(path, "rb").read()
    print("LOOKED", sum(p.encode() in data for p in promises), "promises;",
          "the framework is in it:", b"RMP: " in data, len(data), "bytes", path)
