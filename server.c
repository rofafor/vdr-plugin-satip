/*
 * server.c: SAT>IP plugin for the Video Disk Recorder
 *
 * See the README file for copyright information and how to reach the author.
 *
 */

#include <vdr/sources.h>

#include "config.h"
#include "common.h"
#include "log.h"
#include "server.h"

// --- cSatipFrontend ---------------------------------------------------------

cSatipFrontend::cSatipFrontend(const int indexP, const char *descriptionP)
: indexM(indexP),
  sourceM(0),
  transponderM(0),
  deviceIdM(-1),
  pinnedM(false),
  descriptionM(descriptionP)
{
  memset(sourcesM, 0, sizeof(sourcesM));
}

cSatipFrontend::~cSatipFrontend()
{
}

bool cSatipFrontend::AddSource(int sourceP)
{
  for (unsigned int i = 0; i < ELEMENTS(sourcesM); ++i) {
      if (sourcesM[i] == sourceP)
         return true;
      if (!sourcesM[i]) {
         sourcesM[i] = sourceP;
         return true;
         }
      }
  return false;
}

bool cSatipFrontend::ProvidesSource(int sourceP)
{
  if (!HasSources())
     return true;
  for (unsigned int i = 0; (i < ELEMENTS(sourcesM)) && sourcesM[i]; ++i) {
      if (sourcesM[i] == sourceP)
         return true;
      }
  return false;
}

// --- cSatipFrontends --------------------------------------------------------

bool cSatipFrontends::Matches(int deviceIdP, int sourceP, int transponderP, int *frontendP)
{
  for (cSatipFrontend *f = First(); f; f = Next(f)) {
      if (f->Attached() && (f->DeviceId() == deviceIdP) && f->IsTunedTo(sourceP, transponderP)) {
         if (frontendP)
            *frontendP = f->RequestId();
         return true;
         }
      }
  return false;
}

cSatipFrontend *cSatipFrontends::Assign(int deviceIdP, int sourceP, int transponderP, int *frontendP)
{
  cSatipFrontend *tmp = NULL;
  // Prefer the one the device already holds
  for (cSatipFrontend *f = First(); f; f = Next(f)) {
      if (!f->ProvidesSource(sourceP))  // frontend is not wired to this source
         continue;
      if (f->DeviceId() == deviceIdP) {
         tmp = f;
         break;
         }
      if (!f->Attached()) {
         tmp = f;
         }
      }
  if (tmp) {
     tmp->SetTransponder(sourceP, transponderP);
     // Reserve it for the device now: the tuner thread connects later, and with fe= pinning
     // a second device must not be handed the same frontend in between.
     tmp->Attach(deviceIdP);
     if (frontendP)
        *frontendP = tmp->RequestId();
     debug9("%s assigned TP %d (%s) to %s/#%d", __PRETTY_FUNCTION__, transponderP, *cSource::ToString(sourceP), *tmp->Description(), tmp->Index());
     return tmp;
     }
  return NULL;
}

bool cSatipFrontends::CanAssign(int deviceIdP, int sourceP)
{
  for (cSatipFrontend *f = First(); f; f = Next(f)) {
      if (f->ProvidesSource(sourceP) && (!f->Attached() || (f->DeviceId() == deviceIdP)))
         return true;
      }
  return false;
}

cSatipFrontend *cSatipFrontends::Attach(int deviceIdP, int sourceP, int transponderP)
{
  cSatipFrontend *tmp = NULL;
  for (cSatipFrontend *f = First(); f; f = Next(f)) {
      // never take over a frontend another device holds: with fe= pinning it is that device's tuner
      if (f->IsTunedTo(sourceP, transponderP) && (!f->Attached() || (f->DeviceId() == deviceIdP))) {
         tmp = f;
         if (f->DeviceId() == deviceIdP) {
            break;
            }
         }
      }

  if (tmp) {
     tmp->Attach(deviceIdP);
     debug9("%s attached deviceId %d (TP %d) to %s/#%d", __PRETTY_FUNCTION__, deviceIdP, transponderP, *tmp->Description(), tmp->Index());
     return tmp;
     }
  error("%s no Frontend found for attaching deviceID %d (TP %d)", __PRETTY_FUNCTION__, deviceIdP, transponderP);
  return NULL;
}

bool cSatipFrontends::Detach(int deviceIdP)
{
  // A device holds at most one frontend; free whatever it holds, whatever it was tuned to.
  bool result = false;
  for (cSatipFrontend *f = First(); f; f = Next(f)) {
      if (f->DeviceId() == deviceIdP) {
         f->Detach(deviceIdP);
         debug9("%s detached deviceID %d from %s/#%d", __PRETTY_FUNCTION__, deviceIdP, *f->Description(), f->Index());
         result = true;
         }
      }
  return result;
}

void cSatipFrontends::Release(int deviceIdP, cSatipFrontend *keepP)
{
  // A device uses one frontend at a time: when it retunes within its session to a
  // frontend wired to another source, the frontend it used before is free again.
  for (cSatipFrontend *f = First(); f; f = Next(f)) {
      if ((f != keepP) && (f->DeviceId() == deviceIdP)) {
         f->Detach(deviceIdP);
         debug9("%s released deviceID %d from %s/#%d", __PRETTY_FUNCTION__, deviceIdP, *f->Description(), f->Index());
         }
      }
}

bool cSatipFrontends::Bind(int indexP, int sourceP)
{
  bool result = false;
  for (cSatipFrontend *f = First(); f; f = Next(f)) {
      if (f->Index() == indexP)
         result = f->AddSource(sourceP);
      }
  // Once one frontend is bound, all of them are requested by number: otherwise
  // the server could hand a bound frontend to a request for another source.
  if (result) {
     for (cSatipFrontend *f = First(); f; f = Next(f))
         f->Pin();
     }
  return result;
}

// --- cSatipServer -----------------------------------------------------------

cSatipServer::cSatipServer(const char *srcAddressP, const char *addressP, const int portP, const char *modelP, const char *filtersP, const char *descriptionP, const int quirkP)
: srcAddressM((srcAddressP && *srcAddressP) ? srcAddressP : ""),
  addressM((addressP && *addressP) ? addressP : "0.0.0.0"),
  modelM((modelP && *modelP) ? modelP : "DVBS-1"),
  filtersM((filtersP && *filtersP) ? filtersP : ""),
  descriptionM(!isempty(descriptionP) ? descriptionP : "MyBrokenHardware"),
  quirksM(""),
  portM(portP),
  quirkM(quirkP),
  hasCiM(false),
  activeM(true),
  createdM(time(NULL)),
  lastSeenM(0)
{
  memset(sourceFiltersM, 0, sizeof(sourceFiltersM));
  if (!isempty(*filtersM)) {
     char *s, *p = strdup(*filtersM);
     char *r = strtok_r(p, ",", &s);
     unsigned int i = 0;
     bool bound = false;
     while (r) {
           char *fe = strchr(r, '@');  // "S19.2E@1-2": source wired to frontends 1 and 2 only
           if (fe) {
              *fe = 0;
              bound = true;
              }
           int t = cSource::FromString(skipspace(r));
           if (t && i < ELEMENTS(sourceFiltersM))
              sourceFiltersM[i++] = t;
           r = strtok_r(NULL, ",", &s);
           }
     if (i) {
        filtersM = "";
        for (unsigned int j = 0; j < i; ++j)
            filtersM = cString::sprintf("%s%s%s", *filtersM, isempty(*filtersM) ? "" : ",", *cSource::ToString(sourceFiltersM[j]));
        if (bound)
           filtersM = filtersP;
        debug3("%s filters=%s", __PRETTY_FUNCTION__, *filtersM);
        }
     FREE_POINTER(p);
     }
  if (!SatipConfig.GetDisableServerQuirks()) {
     // These devices contain a session id bug:
     // Inverto Airscreen Server IDL 400 ?
     // Elgato EyeTV Netstream 4Sat ?
     if (strstr(*descriptionM, "GSSBOX") ||                    // Grundig Sat Systems GSS.box DSI 400
         strstr(*descriptionM, "DIGIBIT") ||                   // Telestar Digibit R1
         strstr(*descriptionM, "Multibox-") ||                 // Inverto IDL-400s: Multibox-<MMAACC>:SAT>IP
         strstr(*descriptionM, "Triax SatIP Converter")        // Triax TSS 400
        )
        quirkM |= eSatipQuirkSessionId;
     // These devices contain support for RTP over TCP:
     if (strstr(*descriptionM, "minisatip") ||                 // minisatip server
         strstr(*descriptionM, "DVBViewer")                    // DVBViewer Media Server
        )
        quirkM |= eSatipQuirkRtpOverTcp;
     // These devices contain a play (add/delpids) parameter bug:
     if (strstr(*descriptionM, "FRITZ!WLAN Repeater DVB-C") || // FRITZ!WLAN Repeater DVB-C
         strstr(*descriptionM, "fritzdvbc")                    // FRITZ!WLAN Repeater DVB-C (old firmware)
        )
        quirkM |= eSatipQuirkPlayPids;
     // These devices contain a frontend locking bug:
     if (strstr(*descriptionM, "FRITZ!WLAN Repeater DVB-C") || // FRITZ!WLAN Repeater DVB-C
         strstr(*descriptionM, "fritzdvbc") ||                 // FRITZ!WLAN Repeater DVB-C (old firmware)
         strstr(*descriptionM, "Schwaiger Sat>IP Server")      // Schwaiger MS41IP
        )
        quirkM |= eSatipQuirkForceLock;
     // These devices support the X_PMT protocol extension:
     if (strstr(*descriptionM, "OctopusNet") ||                // Digital Devices OctopusNet
         strstr(*descriptionM, "minisatip")                    // minisatip server
        )
        quirkM |= eSatipQuirkCiXpmt;
     // These devices support the TNR protocol extension:
     if (strstr(*descriptionM, "DVBViewer")                    // DVBViewer Media Server
        )
        quirkM |= eSatipQuirkCiTnr;
     // These devices don't support auto-detection of pilot tones:
     if (strstr(*descriptionM, "GSSBOX") ||                    // Grundig Sat Systems GSS.box DSI 400
         strstr(*descriptionM, "DIGIBIT") ||                   // Telestar Digibit R1
         strstr(*descriptionM, "Multibox-") ||                 // Inverto IDL-400s: Multibox-<MMAACC>:SAT>IP
         strstr(*descriptionM, "Triax SatIP Converter") ||     // Triax TSS 400
         strstr(*descriptionM, "KATHREIN SatIP Server")        // Kathrein ExIP 414/E
        )
        quirkM |= eSatipQuirkForcePilot;
     // These devices require TEARDOWN before new PLAY command:
     if (strstr(*descriptionM, "FRITZ!WLAN Repeater DVB-C") || // FRITZ!WLAN Repeater DVB-C
         strstr(*descriptionM, "fritzdvbc")                    // FRITZ!WLAN Repeater DVB-C (old firmware)
        )
        quirkM |= eSatipQuirkTearAndPlay;
     }
  if ((quirkM & eSatipQuirkMask) & eSatipQuirkSessionId)
     quirksM = cString::sprintf("%s%sSessionId", *quirksM, isempty(*quirksM) ? "" : ",");
  if ((quirkM & eSatipQuirkMask) & eSatipQuirkPlayPids)
     quirksM = cString::sprintf("%s%sPlayPids", *quirksM, isempty(*quirksM) ? "" : ",");
  if ((quirkM & eSatipQuirkMask) & eSatipQuirkForceLock)
     quirksM = cString::sprintf("%s%sForceLock", *quirksM, isempty(*quirksM) ? "" : ",");
  if ((quirkM & eSatipQuirkMask) & eSatipQuirkRtpOverTcp)
     quirksM = cString::sprintf("%s%sRtpOverTcp", *quirksM, isempty(*quirksM) ? "" : ",");
  if ((quirkM & eSatipQuirkMask) & eSatipQuirkCiXpmt)
     quirksM = cString::sprintf("%s%sCiXpmt", *quirksM, isempty(*quirksM) ? "" : ",");
  if ((quirkM & eSatipQuirkMask) & eSatipQuirkCiTnr)
     quirksM = cString::sprintf("%s%sCiTnr", *quirksM, isempty(*quirksM) ? "" : ",");
  if ((quirkM & eSatipQuirkMask) & eSatipQuirkForcePilot)
     quirksM = cString::sprintf("%s%sForcePilot", *quirksM, isempty(*quirksM) ? "" : ",");
  debug3("%s description=%s quirks=%s", __PRETTY_FUNCTION__, *descriptionM, *quirksM);
  // These devices support external CI
  if (strstr(*descriptionM, "OctopusNet") ||            // Digital Devices OctopusNet
      strstr(*descriptionM, "minisatip") ||             // minisatip server
      strstr(*descriptionM, "DVBViewer")                // DVBViewer Media Server
     ) {
     hasCiM = true;
     }
  char *s, *p = strdup(*modelM);
  char *r = strtok_r(p, ",", &s);
  while (r) {
        char *c;
        if (c = strstr(r, "DVBS2-")) {
           int count = atoi(c + 6);
           for (int i = 1; i <= count; ++i)
               frontendsM[eSatipFrontendDVBS2].Add(new cSatipFrontend(i, "DVB-S2"));
           }
        else if (c = strstr(r, "DVBT-")) {
           int count = atoi(c + 5);
           for (int i = 1; i <= count; ++i)
               frontendsM[eSatipFrontendDVBT].Add(new cSatipFrontend(i, "DVB-T"));
           }
        else if (c = strstr(r, "DVBT2-")) {
           int count = atoi(c + 6);
           for (int i = 1; i <= count; ++i)
               frontendsM[eSatipFrontendDVBT2].Add(new cSatipFrontend(i, "DVB-T2"));
           }
        else if (c = strstr(r, "DVBC-")) {
           int count = atoi(c + 5);
           for (int i = 1; i <= count; ++i)
               frontendsM[eSatipFrontendDVBC].Add(new cSatipFrontend(i, "DVB-C"));
           }
        else if (c = strstr(r, "DVBC2-")) {
           int count = atoi(c + 6);
           for (int i = 1; i <= count; ++i)
               frontendsM[eSatipFrontendDVBC2].Add(new cSatipFrontend(i, "DVB-C2"));
           }
        else if (c = strstr(r, "ATSC-")) {
           int count = atoi(c + 5);
           for (int i = 1; i <= count; ++i)
               frontendsM[eSatipFrontendATSC].Add(new cSatipFrontend(i, "ATSC"));
           }
        r = strtok_r(NULL, ",", &s);
        }
  FREE_POINTER(p);
  if (strchr(*filtersM, '@'))
     BindFrontends(*filtersM);
}

void cSatipServer::BindFrontends(const char *filtersP)
{
  // "S19.2E@1-2,S28.2E@3+4": satellite frontends wired to one source each, e.g. one
  // LNB per input. Such a frontend is requested with "fe=" and only for its sources.
  char *s, *p = strdup(filtersP);
  char *r = strtok_r(p, ",", &s);
  while (r) {
        char *fe = strchr(r, '@');
        if (fe) {
           *fe++ = 0;
           int source = cSource::FromString(skipspace(r));
           if (!cSource::IsType(source, 'S'))
              error("Frontend binding '%s@%s' ignored: only satellite sources can be bound", r, fe);
           else {
              char *s2, *r2 = strtok_r(fe, "+", &s2);
              while (r2) {
                    int first = atoi(r2), last = first;
                    char *dash = strchr(r2, '-');
                    if (dash)
                       last = atoi(dash + 1);
                    for (int n = first; (n > 0) && (n <= last); ++n) {
                        if (frontendsM[eSatipFrontendDVBS2].Bind(n, source))
                           debug3("%s DVB-S2 frontend #%d bound to %s", __PRETTY_FUNCTION__, n, *cSource::ToString(source));
                        else
                           error("Frontend binding: no DVB-S2 frontend #%d for %s", n, *cSource::ToString(source));
                        }
                    r2 = strtok_r(NULL, "+", &s2);
                    }
              }
           }
        r = strtok_r(NULL, ",", &s);
        }
  FREE_POINTER(p);
}

cSatipServer::~cSatipServer()
{
}

int cSatipServer::Compare(const cListObject &listObjectP) const
{
  const cSatipServer *s = (const cSatipServer *)&listObjectP;
  int result = strcasecmp(*addressM, *s->addressM);
  if (!result) {
     result = strcasecmp(*modelM, *s->modelM);
     if (!result)
        result = strcasecmp(*descriptionM, *s->descriptionM);
     }
  return result;
}

bool cSatipServer::IsValidSource(int sourceP)
{
  if (sourceFiltersM[0]) {
     for (unsigned int i = 0; i < ELEMENTS(sourceFiltersM); ++i) {
         if (sourceP == sourceFiltersM[i]) {
            return true;
            }
         }
     return false;
     }
  return true;
}

bool cSatipServer::Assign(int deviceIdP, int sourceP, int systemP, int transponderP, int *frontendP)
{
  cSatipFrontend *f = NULL;
  if (IsValidSource(sourceP)) {
     if (cSource::IsType(sourceP, 'S'))
        f = frontendsM[eSatipFrontendDVBS2].Assign(deviceIdP, sourceP, transponderP, frontendP);
     else if (cSource::IsType(sourceP, 'T')) {
        if (systemP)
           f = frontendsM[eSatipFrontendDVBT2].Assign(deviceIdP, sourceP, transponderP, frontendP);
        else if (!(f = frontendsM[eSatipFrontendDVBT].Assign(deviceIdP, sourceP, transponderP, frontendP)))
           f = frontendsM[eSatipFrontendDVBT2].Assign(deviceIdP, sourceP, transponderP, frontendP);
        }
     else if (cSource::IsType(sourceP, 'C')) {
        if (systemP)
           f = frontendsM[eSatipFrontendDVBC2].Assign(deviceIdP, sourceP, transponderP, frontendP);
        else if (!(f = frontendsM[eSatipFrontendDVBC].Assign(deviceIdP, sourceP, transponderP, frontendP)))
           f = frontendsM[eSatipFrontendDVBC2].Assign(deviceIdP, sourceP, transponderP, frontendP);
        }
     else if (cSource::IsType(sourceP, 'A'))
        f = frontendsM[eSatipFrontendATSC].Assign(deviceIdP, sourceP, transponderP, frontendP);
     }
  if (!f) {
     error("no assignable frontend found [device %u]", deviceIdP);
     return false;
     }
  // a device uses one frontend at a time: the one it held before (maybe on another source) is free now
  for (int j = 0; j < eSatipFrontendCount; ++j)
      frontendsM[j].Release(deviceIdP, f);
  return true;
}

bool cSatipServer::CanAssign(int deviceIdP, int sourceP, int systemP)
{
  if (IsValidSource(sourceP)) {
     if (cSource::IsType(sourceP, 'S'))
        return frontendsM[eSatipFrontendDVBS2].CanAssign(deviceIdP, sourceP);
     else if (cSource::IsType(sourceP, 'T'))
        return (systemP ? false : frontendsM[eSatipFrontendDVBT].CanAssign(deviceIdP, sourceP)) || frontendsM[eSatipFrontendDVBT2].CanAssign(deviceIdP, sourceP);
     else if (cSource::IsType(sourceP, 'C'))
        return (systemP ? false : frontendsM[eSatipFrontendDVBC].CanAssign(deviceIdP, sourceP)) || frontendsM[eSatipFrontendDVBC2].CanAssign(deviceIdP, sourceP);
     else if (cSource::IsType(sourceP, 'A'))
        return frontendsM[eSatipFrontendATSC].CanAssign(deviceIdP, sourceP);
     }
  return false;
}

bool cSatipServer::Matches(int sourceP)
{
  if (IsValidSource(sourceP)) {
     if (cSource::IsType(sourceP, 'S'))
        return GetModulesDVBS2();
     else if (cSource::IsType(sourceP, 'T'))
        return GetModulesDVBT() || GetModulesDVBT2();
     else if (cSource::IsType(sourceP, 'C'))
        return GetModulesDVBC() || GetModulesDVBC2();
     else if (cSource::IsType(sourceP, 'A'))
        return GetModulesATSC();
     }
  return false;
}

bool cSatipServer::Matches(int deviceIdP, int sourceP, int systemP, int transponderP, int *frontendP)
{
  bool result = false;
  if (IsValidSource(sourceP)) {
     if (cSource::IsType(sourceP, 'S'))
        result = frontendsM[eSatipFrontendDVBS2].Matches(deviceIdP, sourceP, transponderP, frontendP);
     else if (cSource::IsType(sourceP, 'T')) {
        if (systemP)
           result = frontendsM[eSatipFrontendDVBT2].Matches(deviceIdP, sourceP, transponderP, frontendP);
        else
           result = frontendsM[eSatipFrontendDVBT].Matches(deviceIdP, sourceP, transponderP, frontendP) || frontendsM[eSatipFrontendDVBT2].Matches(deviceIdP, sourceP, transponderP, frontendP);
        }
     else if (cSource::IsType(sourceP, 'C')) {
        if (systemP)
           result = frontendsM[eSatipFrontendDVBC2].Matches(deviceIdP, sourceP, transponderP, frontendP);
        else
           result = frontendsM[eSatipFrontendDVBC].Matches(deviceIdP, sourceP, transponderP, frontendP) || frontendsM[eSatipFrontendDVBC2].Matches(deviceIdP, sourceP, transponderP, frontendP);
        }
     else if (cSource::IsType(sourceP, 'A'))
        result = frontendsM[eSatipFrontendATSC].Matches(deviceIdP, sourceP, transponderP, frontendP);
     }
  return result;
}

void cSatipServer::Attach(int deviceIdP, int sourceP, int transponderP)
{
  for (int i = 0; i < eSatipFrontendCount; ++i) {
      cSatipFrontend *f = frontendsM[i].Attach(deviceIdP, sourceP, transponderP);
      if (f) {
         for (int j = 0; j < eSatipFrontendCount; ++j)
             frontendsM[j].Release(deviceIdP, f);
         return;
         }
      }
}

void cSatipServer::Detach(int deviceIdP)
{
  for (int i = 0; i < eSatipFrontendCount; ++i)
      frontendsM[i].Detach(deviceIdP);
}

int cSatipServer::GetModulesDVBS2(void)
{
  return frontendsM[eSatipFrontendDVBS2].Count();
}

int cSatipServer::GetModulesDVBT(void)
{
  return frontendsM[eSatipFrontendDVBT].Count();
}

int cSatipServer::GetModulesDVBT2(void)
{
  return frontendsM[eSatipFrontendDVBT2].Count();
}

int cSatipServer::GetModulesDVBC(void)
{
  return frontendsM[eSatipFrontendDVBC].Count();
}

int cSatipServer::GetModulesDVBC2(void)
{
  return frontendsM[eSatipFrontendDVBC2].Count();
}

int cSatipServer::GetModulesATSC(void)
{
  return frontendsM[eSatipFrontendATSC].Count();
}

// --- cSatipServers ----------------------------------------------------------

cSatipServer *cSatipServers::Find(cSatipServer *serverP)
{
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s->Compare(*serverP) == 0)
         return s;
      }
  return NULL;
}

cSatipServer *cSatipServers::Find(int sourceP)
{
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s->Matches(sourceP))
         return s;
      }
  return NULL;
}

cSatipServer *cSatipServers::Assign(int deviceIdP, int sourceP, int transponderP, int systemP, int *frontendP)
{
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s->IsActive() && s->Matches(deviceIdP, sourceP, systemP, transponderP, frontendP))
         return s;
      }
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s->IsActive() && s->Assign(deviceIdP, sourceP, systemP, transponderP, frontendP))
         return s;
      }
  return NULL;
}

bool cSatipServers::CanAssign(int deviceIdP, int sourceP, int systemP)
{
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s->IsActive() && s->CanAssign(deviceIdP, sourceP, systemP))
         return true;
      }
  return false;
}

cSatipServer *cSatipServers::Update(cSatipServer *serverP)
{
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s->Compare(*serverP) == 0) {
         s->Update();
         return s;
         }
      }
  return NULL;
}

void cSatipServers::Activate(cSatipServer *serverP, bool onOffP)
{
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s == serverP) {
         s->Activate(onOffP);
         break;
         }
      }
}

void cSatipServers::Attach(cSatipServer *serverP, int deviceIdP, int sourceP, int transponderP)
{
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s == serverP) {
         s->Attach(deviceIdP, sourceP, transponderP);
         break;
         }
      }
}

void cSatipServers::Detach(cSatipServer *serverP, int deviceIdP)
{
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s == serverP) {
         s->Detach(deviceIdP);
         break;
         }
      }
}

bool cSatipServers::IsQuirk(cSatipServer *serverP, int quirkP)
{
  bool result = false;
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s == serverP) {
         result = s->Quirk(quirkP);
         break;
         }
      }
  return result;
}

bool cSatipServers::HasCI(cSatipServer *serverP)
{
  bool result = false;
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s == serverP) {
         result = s->HasCI();
         break;
         }
      }
  return result;
}

void cSatipServers::Cleanup(uint64_t intervalMsP)
{
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (!intervalMsP || (s->LastSeen() > intervalMsP)) {
         info("Removing server %s (%s %s)", s->Description(), s->Address(), s->Model());
         Del(s);
         }
      }
}

cString cSatipServers::GetSrcAddress(cSatipServer *serverP)
{
  cString address = "";
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s == serverP) {
         address = s->SrcAddress();
         break;
         }
      }
  return address;
}

cString cSatipServers::GetAddress(cSatipServer *serverP)
{
  cString address = "";
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s == serverP) {
         address = s->Address();
         break;
         }
      }
  return address;
}

int cSatipServers::GetPort(cSatipServer *serverP)
{
  int port = SATIP_DEFAULT_RTSP_PORT;
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s == serverP) {
         port = s->Port();
         break;
         }
      }
  return port;
}

cString cSatipServers::GetString(cSatipServer *serverP)
{
  cString list = "";
  for (cSatipServer *s = First(); s; s = Next(s)) {
      if (s == serverP) {
         list = cString::sprintf("%s|%s|%s", s->Address(), s->Model(), s->Description());
         break;
         }
      }
  return list;
}

cString cSatipServers::List(void)
{
  cString list = "";
  for (cSatipServer *s = First(); s; s = Next(s))
      if (isempty(s->SrcAddress()))
         list = cString::sprintf("%s%c %s|%s|%s\n", *list, s->IsActive() ? '+' : '-', s->Address(), s->Model(), s->Description());
      else
         list = cString::sprintf("%s%c %s@%s|%s|%s\n", *list, s->IsActive() ? '+' : '-', s->SrcAddress(), s->Address(), s->Model(), s->Description());
  return list;
}

int cSatipServers::NumProvidedSystems(void)
{
  int count = 0;
  for (cSatipServer *s = First(); s; s = Next(s)) {
      // DVB-S2: qpsk, 8psk, 16apsk, 32apsk
      count += s->GetModulesDVBS2() * 4;
      // DVB-T: qpsk, qam16, qam64
      count += s->GetModulesDVBT() * 3;
      // DVB-T2: qpsk, qam16, qam64, qam256
      count += s->GetModulesDVBT2() * 4;
      // DVB-C: qam64, qam128, qam256
      count += s->GetModulesDVBC() * 3;
      // DVB-C2: qam16, qam32, qam64, qam128, qam256
      count += s->GetModulesDVBC2() * 5;
      // ATSC: 8vbs, 16vbs, qam256
      count += s->GetModulesATSC() * 3;
      }
  return count;
}
