// Test of the frontend binding in server.c, linked with stand-ins for the VDR functions it uses.
// Build and run in the plugin directory, with the VDR headers installed:
//   g++ -g -fsanitize=address,undefined -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -DPLUGIN_NAME_I18N="\"satip\"" -I. \
//       -o frontend-binding test/frontend-binding.cc server.c config.c && ./frontend-binding
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vdr/tools.h>
#include <vdr/thread.h>
#include <vdr/sources.h>
#include "config.h"
#include "server.h"

// ---- stand-ins for VDR ----
int SysLogLevel = 3;
void syslog_with_tid(int, const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); printf("\n"); va_end(a); }
bool isempty(const char *s) { if (!s) return true; while (*s == ' ') s++; return !*s; }
cListObject::cListObject(void) { prev = next = NULL; }
cListObject::~cListObject() {}
void cListObject::Append(cListObject *o) { next = o; o->prev = this; }
void cListObject::Unlink(void) { if (next) next->prev = prev; if (prev) prev->next = next; next = prev = NULL; }
cRwLock::cRwLock(bool) {}
cRwLock::~cRwLock() {}
cStateLock::cStateLock(const char *) {}
cListBase::cListBase(const char *) { objects = lastObject = NULL; count = 0; needsLocking = NULL; useGarbageCollector = false; }
cListBase::~cListBase() { Clear(); }
void cListBase::Add(cListObject *o, cListObject *) { if (lastObject) lastObject->Append(o); else objects = o; lastObject = o; count++; }
void cListBase::Del(cListObject *o, bool d) { if (o == objects) objects = o->Next(); if (o == lastObject) lastObject = o->Prev(); o->Unlink(); if (d) delete o; count--; }
void cListBase::Move(int, int) {}
void cListBase::Clear(void) { while (objects) { cListObject *o = objects->Next(); delete objects; objects = o; } lastObject = NULL; count = 0; }
cString::cString(const char *S, bool T) { s = T ? (char *)S : S ? strdup(S) : NULL; }
cString::cString(const cString &S) { s = S.s ? strdup(S.s) : NULL; }
cString::~cString() { free(s); }
cString &cString::operator=(const cString &S) { if (this != &S) { free(s); s = S.s ? strdup(S.s) : NULL; } return *this; }
cString &cString::operator=(cString &&S) { if (this != &S) { free(s); s = S.s; S.s = NULL; } return *this; }
cString &cString::operator=(const char *S) { if (s != S) { free(s); s = S ? strdup(S) : NULL; } return *this; }
cString cString::sprintf(const char *f, ...) { va_list a; va_start(a, f); char *b = NULL; if (vasprintf(&b, f, a) < 0) b = NULL; va_end(a); return cString(b, true); }
cTimeMs::cTimeMs(int) { begin = 0; }
void cTimeMs::Set(int) {}
uint64_t cTimeMs::Elapsed(void) const { return 0; }
int cSource::FromString(const char *s) {  // "S19.2E" -> sat code with position, as VDR does
  if (!s || !*s) return 0;
  int code = (int(s[0]) << 24);
  if (s[0] == 'S') { int p = int(atof(s + 1) * 10 + 0.5); if (strchr(s, 'W')) p = -p; code |= (p & 0xFFFF); }
  return code;
}
cString cSource::ToString(int c) {
  char t = (c >> 24) & 0xFF;
  if (t == 'S') { int p = c & 0xFFFF; if (p & 0x8000) p -= 0x10000; return cString::sprintf("S%d.%d%c", abs(p) / 10, abs(p) % 10, p < 0 ? 'W' : 'E'); }
  return cString::sprintf("%c", t);
}

// ---- test ----
static int fails = 0;
#define TEST(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } else printf("ok   %s\n", #c); } while (0)

int main(void)
{
  int S19 = cSource::FromString("S19.2E"), S28 = cSource::FromString("S28.2E"), T = cSource::FromString("T");
  int tp = 10847 + 200000;  // same transponder number on both satellites (10847 V)
  int fe;

  // 1. classic config: no binding, no fe=, any frontend for any source (unchanged behaviour)
  {
  cSatipServer s(NULL, "192.168.1.38", 554, "DVBS2-4", "S19.2E,S28.2E", "OctopusNet", 0);
  fe = -1; TEST(s.Assign(1, S19, 0, tp, &fe) && fe == 0);
  fe = -1; TEST(s.Matches(1, S19, 0, tp, &fe) && fe == 0);
  TEST(!s.Matches(1, S28, 0, tp));  // same number, other satellite: not the same transponder
  TEST(!s.Matches(T));
  }
  // 2. one Octopus, inputs 1-2 on 19.2E, 3-4 on 28.2E
  {
  cSatipServer s(NULL, "192.168.1.38", 554, "DVBS2-4", "S19.2E@1-2,S28.2E@3+4", "OctopusNet", 0);
  printf("filters: %s\n", s.Filters());
  TEST(s.Matches(S19) && s.Matches(S28) && !s.Matches(T));
  // four devices: 19.2 gets fe 1 and 2, 28.2 gets fe 3 and 4, a fifth finds nothing.
  // Assign reserves at once: no Attach (tuner thread) in between.
  fe = 0; TEST(s.Assign(1, S19, 0, tp, &fe) && fe == 2);  // last free one, as upstream does
  fe = 0; TEST(s.Assign(2, S19, 0, tp + 1, &fe) && fe == 1);
  fe = 0; TEST(!s.Assign(5, S19, 0, tp + 2, &fe));  // both 19.2 frontends reserved, 28.2 ones not taken
  TEST(!s.CanAssign(5, S19, 0) && s.CanAssign(1, S19, 0) && s.CanAssign(5, S28, 0));  // what VDR is told
  s.Attach(1, S19, tp); s.Attach(2, S19, tp + 1);  // the tuner threads connect
  fe = 0; TEST(s.Matches(1, S19, 0, tp, &fe) && fe == 2);
  fe = 0; TEST(s.Assign(3, S28, 0, tp, &fe) && (fe == 3 || fe == 4)); int fe3 = fe;
  fe = 0; TEST(s.Matches(3, S28, 0, tp, &fe) && fe == fe3);  // retune of device 3 on the same transponder: same fe
  TEST(!s.Matches(1, S28, 0, tp));  // device 1 is on 19.2 10847 V, not 28.2 10847 V
  fe = 0; TEST(s.Assign(4, S28, 0, tp + 5, &fe) && fe == 7 - fe3);
  TEST(!s.CanAssign(1, S28, 0));  // device 1 cannot get a 28.2 frontend now
  fe = 0; TEST(!s.Assign(1, S28, 0, tp + 9, &fe));
  // device 4 ends (release): its frontend is free whatever it was tuned to last
  s.Assign(4, S28, 0, tp + 6);  // retuned in place, the tuner thread may still know tp + 5
  s.Detach(4);
  TEST(s.CanAssign(1, S28, 0));
  // device 1 moves to 28.2: gets that frontend, and its 19.2 one is free at once
  fe = 0; TEST(s.Assign(1, S28, 0, tp + 9, &fe) && fe == 7 - fe3);
  TEST(s.CanAssign(5, S19, 0));
  fe = 0; TEST(s.Assign(5, S19, 0, tp + 2, &fe) && fe == 2);
  // a device must not attach to a frontend another device holds, even on the same transponder
  s.Attach(6, S19, tp + 2);
  fe = 0; TEST(s.Matches(5, S19, 0, tp + 2, &fe) && fe == 2);
  TEST(!s.Matches(6, S19, 0, tp + 2));
  // device 5 stops, device 6 can have it
  s.Detach(5);
  fe = 0; TEST(s.Assign(6, S19, 0, tp + 2, &fe) && fe == 2);
  }
  // 3. dual box DVBS2-2,DVBT2-2: binding on satellite frontends only, DVB-T unchanged
  {
  cSatipServer s(NULL, "192.168.1.38", 554, "DVBS2-2,DVBT2-2", "S28.2E@2,T", "OctopusNet", 0);
  fe = -1; TEST(s.Assign(1, S28, 0, tp, &fe) && fe == 2);
  fe = -1; TEST(s.Assign(2, S28, 0, tp + 1, &fe) && fe == 1);  // frontend 1 unbound: any source, but requested by number
  fe = -1; TEST(s.Assign(3, T, 0, 506000, &fe) && fe == 0);  // DVB-T: no binding, server picks
  }
  printf("%s (%d failures)\n", fails ? "FAILED" : "PASSED", fails);
  return !!fails;
}
