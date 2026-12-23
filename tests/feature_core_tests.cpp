// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/upstream_logic.hpp"
#include "tesla_port/feature_config.hpp"
#include "tesla_port/vehicle_config.hpp"
#include "tesla_port/auto_blinker_planner.hpp"
#include "tesla_port/feature_preview.hpp"
#include "tesla_port/feature_controller.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); std::abort(); } } while (0)
using namespace tesla_port;

static AutoBlinkerInputs request(uint32_t now, uint8_t dir = 1, bool alc = true) {
  return {now, now, dir, true, alc, false};
}
static void defaultOffAndModels() {
  CHECK(FeatureConfiguration{}.requested == 0 && kIntegratedActuators == 0);
  CHECK(featureConfigurationValid(FeatureConfiguration{}));
  for (uint8_t model = 1; model <= 5; ++model) {
    auto c = featureDefaultsForVehicle(model);
    CHECK(c.vehicle == model && c.requested == 0 && c.preview == 0);
    if (model == VEHICLE_MODEL_3_HIGHLAND) {
      CHECK(!featureVehicleSelectionValid(c));
      c.turnSignal = TURN_SIGNAL_STALKLESS;
    }
    CHECK(featureVehicleSelectionValid(c));
    for (uint8_t logical = 0; logical < 3; ++logical)
      CHECK(featureLogicalBus(c, c.buses[logical]) == logical);
    c.buses[2] = c.buses[0]; CHECK(!featureConfigurationValid(c));
  }
  auto c = featureDefaultsForVehicle(VEHICLE_MODEL_3_HIGHLAND);
  c.turnSignal = TURN_SIGNAL_STALKLESS; c.requested = 0x80000000u;
  CHECK(!featureConfigurationValid(c));
  CHECK(featureDefaultsForVehicle(255).vehicle == 0);
}
static void admission() {
  FeatureAuthority a;
  CHECK(a.admit(Feature::AutoBlinker, 1, 100, 100, 100) == FeatureAdmission::Disabled);
  a.enabled = featureBit(Feature::AutoBlinker);
  CHECK(a.admit(Feature::AutoBlinker, 1, 100, 100, 100) == FeatureAdmission::NotIntegrated);
  a.integrated = a.enabled;
  CHECK(a.admit(Feature::AutoBlinker, 1, 100, 100, 100) == FeatureAdmission::InvalidConfiguration);
  a.vehicleConfigured = true;
  CHECK(a.admit(Feature::AutoBlinker, 2, 100, 100, 100) == FeatureAdmission::Cancelled);
  CHECK(a.admit(Feature::AutoBlinker, 1, 201, 100, 100) == FeatureAdmission::StaleInput);
  CHECK(a.admit(Feature::AutoBlinker, 1, 100, 100, 100) == FeatureAdmission::TransportUnavailable);
  a.transportAvailable = true;
  CHECK(a.admit(Feature::AutoBlinker, 1, 0x20, 0xfffffff0, 100) == FeatureAdmission::Allowed);
  CHECK(a.admit(Feature::Count, 1, 100, 100, 100) == FeatureAdmission::InvalidConfiguration);
}
static void blinkerDefaultDelayAndOneShot() {
  AutoBlinkerPlanner p;
  CHECK(p.service(request(100)).direction == 0 && !p.status().armed);
  CHECK(p.configure({true, 1000}));
  CHECK(p.service(request(100)).direction == 0 && p.status().armed);
  CHECK(p.service(request(1099)).direction == 0);
  const auto first = p.service(request(1100));
  CHECK(first.direction == 1 && first.token != 0);
  for (unsigned n = 0; n < 100; ++n) CHECK(p.service(request(1200+n*20)).direction == 0);
  CHECK(p.configure({false, 1000})); CHECK(!p.status().armed);
  CHECK(p.service(request(5000)).direction == 0);
  CHECK(!p.configure({true, 30001})); CHECK(!p.configuration().enabled);
}
static void blinkerBlockedLaneAndOpposite() {
  AutoBlinkerPlanner p; CHECK(p.configure({true, 1000}));
  p.service(request(100, 1, false));
  CHECK(p.service(request(1100, 1, false)).direction == 0);
  CHECK(p.status().armed && p.status().retries == 1);
  // Fresh lane eligibility wakes an armed request immediately.
  CHECK(p.service(request(1101, 1, true)).direction == 1);
  // Opposite direction after one successful decision starts a fresh delay.
  CHECK(p.service(request(1200, 2)).direction == 0);
  CHECK(p.service(request(2199, 2)).direction == 0);
  CHECK(p.service(request(2200, 2)).direction == 2);
}
static void blinkerCancellationAndRollover() {
  AutoBlinkerPlanner p; CHECK(p.configure({true, 1000}));
  p.service(request(100));
  auto i = request(500); i.plannerGateOpen = false;
  CHECK(p.service(i).direction == 0 && !p.status().armed);
  p.service(request(1000)); i=request(3001); i.requestDirection=0;
  CHECK(p.service(i).direction == 0 && !p.status().armed);
  p.service(request(4000)); p.resetSession();
  CHECK(!p.status().armed);
  CHECK(p.configure({true, 1000}));
  CHECK(p.service(request(0xffffff00u)).direction == 0);
  CHECK(p.service(request(0x2e7)).direction == 0);
  CHECK(p.service(request(0x2e8)).direction == 1);
  CHECK(p.configure({true,0})); CHECK(p.service(request(0)).direction==1);
  Status previous,next;previous.bootId=next.bootId=10;previous.uptimeMs=5000;next.uptimeMs=10;
  CHECK(statusRestarted(previous,next));
  previous.uptimeMs=0xfffffff0u;next.uptimeMs=20;CHECK(!statusRestarted(previous,next));
  next.bootId=11;CHECK(statusRestarted(previous,next));
  FeatureReplyGate replies;CHECK(!replies.accept(1,0));replies.expect(false,1,0);
  CHECK(!replies.accept(2,1));CHECK(replies.accept(1,1500));CHECK(!replies.accept(1,1500));
  replies.expect(false,3,0);CHECK(!replies.accept(3,1501));
  replies.expect(false,4,0xfffffff0u);replies.expect(true,5,0xfffffff0u);
  CHECK(replies.accept(4,10));CHECK(replies.accept(5,10));
  replies.expect(false,6,50);replies.reset();CHECK(!replies.accept(6,51));
}
static void portablePolicySmoke() {
  // Real upstream policy calls; physical send adapters are intentionally absent.
  CHECK(vehicleProfileAdvancedEapSupported(VEHICLE_MODEL_3_HIGHLAND, VEHICLE_TOPOLOGY_TRIPLE_STANDARD));
  CHECK(!countryOverrideGateOpenPure(COUNTRY_OVERRIDE_STOCK_PURE, true, true));
  CHECK(!countryOverrideGateOpenPure(COUNTRY_OVERRIDE_US_PURE, false, true));
  const auto pedal = pedalMapSessionInitialPure(); CHECK(!pedal.active);
  const gearshift::Config shift; CHECK(!shift.enabled && gearshift::configValid(shift));
  ContinuousApFsmPure continuous; ContApInputs inputs;
  CHECK(continuous.service(inputs).kind == ContApCommandKind::None);
  uint8_t unchanged[8] = {}; uint8_t original[8] = {};
  CHECK(!countryOverrideApply7ffPure(unchanged, 8, COUNTRY_OVERRIDE_STOCK_PURE, MAP_REGION_STOCK_PURE));
  for (unsigned n = 0; n < 8; ++n) CHECK(unchanged[n] == original[n]);
}
static CanFrame ap(uint32_t now, uint32_t epoch = 1, uint8_t bus = 1) {
  CanFrame f; f.timestampMs=now;f.epoch=epoch;f.bus=bus;f.id=0x399;f.dlc=8;
  f.data[0]=5;f.data[5]=0x84;f.data[6]=1;return f; // NOA, left allowed (ALC=6)
}
static CanFrame plannerRequest(uint32_t now, uint8_t bus = 1) {
  auto f=ap(now,1,bus);f.id=0x24a;for(auto& x:f.data)x=0;f.data[7]=2;return f;
}
static void frameDrivenPreview() {
  AutoBlinkerPreview r;
  auto config=featureDefaultsForVehicle(VEHICLE_MODEL_3_HIGHLAND);config.turnSignal=TURN_SIGNAL_STALKLESS;
  CHECK(r.configure(config,500,1));
  for(uint32_t now=100;now<=2000;now+=100){r.observe(ap(now));r.observe(plannerRequest(now));CHECK(r.service(now).direction==0);}
  config.preview=featureBit(Feature::AutoBlinker);CHECK(r.configure(config,500,1));
  unsigned count=0;
  for(uint32_t now=100;now<=2100;now+=100){
    r.observe(ap(now));r.observe(plannerRequest(now));const auto d=r.service(now);
    if(d.direction){CHECK(now==1600&&d.direction==1&&d.token);++count;}
  }
  CHECK(count==1);CHECK(r.cancelToggle(2150));CHECK(r.service(2150).direction==0);
  CHECK(!r.plannerStatus().armed);
  // A source recovery invalidates cached planner/road/NOA evidence together.
  r.observe(ap(2200,2));CHECK(!r.requestFresh(2200));CHECK(r.noaPhase(2200)==1);
  CHECK(r.service(3800).direction==0&&!r.apFresh(3800));
  config.requested=featureBit(Feature::AutoBlinker);CHECK(!r.configure(config));
  config.requested=0;config.preview=featureBit(Feature::Lighting);CHECK(!r.configure(config));
  config.preview=featureBit(Feature::AutoBlinker);config.buses[0]=2;config.buses[1]=0;config.buses[2]=1;
  CHECK(r.configure(config,500,1));r.observe(ap(100,1,1));CHECK(!r.apFresh(100));
  r.observe(ap(200,1,0));CHECK(r.apFresh(200));
}
static FeatureSnapshot featureFixture() {
  FeatureSnapshot s;s.settings.config=featureDefaultsForVehicle(VEHICLE_MODEL_3_HIGHLAND);
  s.settings.config.turnSignal=TURN_SIGNAL_STALKLESS;s.settings.config.preview=featureBit(Feature::AutoBlinker);
  s.settings.delayMs=500;s.settings.stabilizationSeconds=1;
  s.generation=9;s.observed=123;s.decisions=2;s.lastDecisionAt=1600;s.lastToken=4;s.at=1700;
  s.lastDirection=1;s.apFresh=true;s.noaPhase=2;return s;
}
static void featureWireAndController() {
  const auto fixture=featureFixture();uint32_t raw=0;FeaturePreviewSettings decoded;
  CHECK(packFeaturePreviewSettings(fixture.settings,raw));
  CHECK(unpackFeaturePreviewSettings(raw,decoded));CHECK(decoded.config.preview==1&&decoded.delayMs==500);
  auto packet=featureSnapshotPacket(fixture,123);FeatureSnapshot read;
  CHECK(readFeatureSnapshot(packet,read));CHECK(read.lastToken==4&&read.observed==123&&read.actuators==0);
  auto bad=packet;bad.payload[44]=1;CHECK(!readFeatureSnapshot(bad,read));
  bad=packet;bad.payload[5]=bad.payload[4];CHECK(!readFeatureSnapshot(bad,read));
  bad=packet;bad.payload[3]=2;CHECK(!readFeatureSnapshot(bad,read));
  bad=packet;--bad.size;CHECK(!readFeatureSnapshot(bad,read));
  FeatureController c;CHECK(!c.apply(0));CHECK(c.apply(raw));
  for(uint32_t now=100;now<=2100;now+=100){c.observe(ap(now));c.observe(plannerRequest(now));c.service(now);}
  auto s=c.snapshot(2100);CHECK(s.decisions==1&&s.lastDirection==1&&s.observed==42);
  CHECK(s.settings.config.preview==1&&s.actuators==0);
  FeaturePreviewSettings disabled;CHECK(packFeaturePreviewSettings(disabled,raw));CHECK(c.apply(raw));
  s=c.snapshot(2200);CHECK(s.decisions==1&&s.lastDirection==0&&!s.settings.config.preview);
  CHECK(s.generation==3);c.invalidate();CHECK(c.snapshot(2200).generation==4);
}
int main(int argc,char** argv) {
  if(argc==2&&std::strcmp(argv[1],"--feature-golden")==0){
    const auto fixture=featureFixture();uint32_t raw=0;CHECK(packFeaturePreviewSettings(fixture.settings,raw));
    std::printf("%u:",raw);uint8_t wire[kWireCapacity];
    const auto n=encodePacket(featureSnapshotPacket(fixture,123),wire,sizeof(wire));
    for(size_t i=0;i<n;++i)std::printf("%02x",wire[i]);
    std::puts("");
    return 0;
  }
  defaultOffAndModels(); admission(); blinkerDefaultDelayAndOneShot();
  blinkerBlockedLaneAndOpposite(); blinkerCancellationAndRollover(); portablePolicySmoke();
  frameDrivenPreview();
  featureWireAndController();
  std::puts("8 feature core groups passed");
}
