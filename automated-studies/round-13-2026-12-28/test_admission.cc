#include "policy.cc"
int main() {
  p.victimMargin=768;
  assert(!p.admitVictimChange(false,0,true));
  assert(p.admitVictimChange(true,768,false));
  assert(!p.admitVictimChange(true,769,true));
  p.requireIncumbentEvidence=1;
  assert(!p.admitVictimChange(true,0,false));
  assert(p.admitVictimChange(true,0,true));
  puts("Victim-change admission boundaries passed.");
}
