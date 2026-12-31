"""Check the instrument's integration rule on a known event sequence."""
import re,subprocess,sys,tempfile
from pathlib import Path
src=Path(sys.argv[1]).read_text()
code,=re.findall(r"static void mos_tick\([^\n]+\n(?:[^\n]+\n){3}\}",src)
fixture='''
#include <cstdint>
#include <cassert>
static uint64_t mos_last_cycle=0,mos_iso=0;
'''+code+'''
int main(){
    mos_tick(10,0);
    auto first=mos_iso;
    mos_tick(20,1);
    auto second=mos_iso;
    mos_tick(50,2);
    assert(mos_iso-first==10);
    mos_tick(80,1);
    assert(mos_iso-second==30);
    mos_tick(83,0);
    assert(mos_iso==40);
}
'''
with tempfile.TemporaryDirectory() as temp:
    root=Path(temp)
    source=root/"test.cc"
    source.write_text(fixture)
    subprocess.run(["g++","-std=c++17","-fsanitize=undefined",str(source),"-o",str(root/"test")],check=True)
    subprocess.run([str(root/"test")],check=True)
print("Integral distinguishes 10 and 30 isolated cycles from shared residence.")
