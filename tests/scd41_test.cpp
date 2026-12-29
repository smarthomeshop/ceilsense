#include "scd41_fixture.h"
#include "shs_scd41.h"
#include <iostream>

using namespace esphome;
struct Lab {
  shs_scd41::SCD41 chip;
  sensor::Sensor co2, temp, rh, pressure;
  switch_::Switch on{false};
  number::Number target{400}, ref{426};
  text_sensor::TextSensor asc, frc;
  explicit Lab(bool bmp=false) {
    now = 0;
    chip.set_co2(&co2); chip.set_temperature(&temp); chip.set_humidity(&rh);
    chip.set_offset(10); if (bmp) chip.set_pressure(&pressure);
    chip.set_asc_switch(&on); chip.set_asc_target(&target); chip.set_reference(&ref);
    chip.set_asc_status(&asc); chip.set_frc_status(&frc);
  }
  void boot() {
    chip.setup();
    if (pressure.callback) pressure.publish_state(pressure.state);
    chip.calibrate();
    chip.next(1000);
    chip.next(510);
    assert(chip.sent(0x362f) == 0);
  }
  void tick(uint32_t dt) { now += dt; chip.watch(); }
  void samples(int n) {
    for (int i=0; i<n; i++) {
      tick(chip.period);
      if (pressure.callback) pressure.publish_state(pressure.state);
      chip.update();
    }
  }
  void press() {
    chip.calibrate();
    assert(chip.pending);
    const auto reads = chip.reads;
    chip.update();
    assert(chip.reads == reads);
    chip.calibrate();
    chip.next(510);
  }
};

int main() {
  {
    Lab a(true);
    a.boot();
    assert(a.asc.has("Off - confirmed") && !a.chip.target_reads && a.chip.running);
    assert(a.chip.sent(0x241d, 3744) == 1 && a.chip.sent(0x21ac) == 1);
    a.pressure.state = 1013.4f;
    a.samples(2);
    assert(a.chip.sent(0xe000,1013) == 1);
    assert(a.co2.state == 425 && a.temp.state == 42.5f && a.rh.state == 50);
    a.pressure.state = 998;
    a.samples(1); assert(a.chip.sent(0xe000,998) == 1);
    a.target.state = 550; a.tick(500); a.tick(10000);
    a.ref.state = 508; a.tick(100); a.tick(8000);
    assert(a.chip.sent(0x3f86) == 1 && !a.chip.target_reads);
    a.on.state = true; a.tick(100);
    a.target.state = 570; a.tick(4800);
    a.target.state = 600; a.tick(4200);
    a.tick(4999); assert(!a.chip.pending);
    a.tick(1); assert(!a.chip.running);
    a.chip.next(510);
    assert(a.chip.target == 600 && a.chip.target_reads == 2);
    assert(a.chip.sent(0x243a) == 1 && a.chip.sent(0x21ac) == 2 && a.asc.has("target confirmed"));
    a.target.state = 600; a.tick(8000);
    a.target.state = 401; a.tick(10); a.target.state = 600; a.tick(4999); a.tick(6000);
    assert(a.chip.sent(0x3f86) == 2);
    a.target.state = 500; a.tick(10); a.tick(5000);
    a.on.state = false; a.chip.next(510);
    assert(a.chip.sent(0x243a) == 1 && a.chip.running);
    a.tick(5000); a.chip.next(510);
    assert(!a.chip.asc && a.chip.sent(0x243a) == 1 && a.chip.target_reads == 2);
  }
  for (int mode=0; mode<8; ++mode) {
    Lab a;
    a.on.state = true;
    a.target.state = 503;
    if (mode==1) a.chip.silent = true;
    if (mode==2) a.chip.reject = 0x243a;
    if (mode==3) a.chip.ignore_target = true;
    if (mode==4) a.chip.target_read_failure = 2;
    if (mode==5) a.chip.asc_mismatch = true;
    if (mode==6) a.chip.fail_read = 0x2313;
    if (mode==7) a.chip.reject = 0x2416;
    a.boot();
    assert(a.asc.has("target confirmed") == (mode==0));
    if (mode==1 || mode>=5) assert(!a.chip.sent(0x243a));
    if (mode>=5) {
      assert(a.asc.has("retry pending"));
      a.tick(15000);a.chip.next(510);
      assert(a.asc.has("unconfirmed after retry"));
    }
    a.samples(10);
    assert(a.chip.running && a.co2.publications==10 && a.chip.sent(0x3f86)==(mode>=5 ? 2u : 1u));
    if(mode>=5) { a.chip.calibrate(); assert(a.frc.has("ASC mode unconfirmed") && !a.chip.sent(0x362f)); }
    a.target.state = 503; a.tick(20000);
    assert(!a.chip.pending);
  }
  {
    Lab a;
    a.on.state = true; a.boot();
    assert(a.chip.target_reads == 1 && !a.chip.sent(0x243a) && a.asc.has("target confirmed"));
    for (float value : {399.f,601.f,401.5f,NAN,INFINITY}) {
      a.target.state = value; a.tick(1000); a.tick(9000);
      assert(!a.chip.pending && a.asc.has("Invalid"));
    }
    a.target.state = 402; a.tick(1); a.chip.reject = 0x3f86; a.tick(5000);
    a.chip.reject=0; a.chip.next(510); a.chip.next(510); a.tick(20000);
    assert(a.asc.has("target confirmed") && a.chip.running && a.chip.sent(0x243a,402)==1 && !a.chip.pending);
  }
  for (unsigned interval : {30000u,60000u}) {
    Lab a;
    a.chip.period = interval;
    a.boot(); now = UINT32_MAX-90000;
    a.samples(180000/interval+1);
    a.chip.calibrate(); assert(!a.chip.pending && a.frc.has("Blocked"));
    a.samples(1); assert(a.frc.has("Stable")); a.press();
    assert(a.chip.sent(0x362f,426)==1 && !a.chip.running);
    a.chip.calibrate(); a.chip.update(); a.chip.next(410);
    assert(a.chip.running && a.frc.has("confirmed"));
    a.chip.calibrate(); assert(!a.chip.pending && a.chip.sent(0x362f)==1);
    a.samples(9); a.ref.state=2000;
    a.chip.calibrate(); assert(!a.chip.pending);
    a.samples(9); a.press(); a.chip.next(410);
    assert(a.chip.sent(0x362f,2000)==1);
  }
  for (int reason=0; reason<13; ++reason) {
    Lab a(reason==12); a.pressure.state=1013; a.boot(); a.samples(8);
    switch (reason) {
      case 0:a.tick(35001); assert(!a.frc.has("Stable")); break;
      case 1:a.chip.reading=0; a.samples(1);break;
      case 2:a.chip.reading=5001; a.samples(1);break;
      case 3:a.chip.reading=456; a.samples(1);break;
      case 4:a.chip.fail_read=0xec05; a.samples(1);break;
      case 5:a.chip.ready=0x8000; a.samples(1);break;
      case 6:a.ref.state=NAN;break;
      case 7:a.ref.state=399;break;
      case 8:a.ref.state=2001;break;
      case 9:a.ref.state=425.5f;break;
      case 10:a.chip.update();break;
      case 11:a.on.state=true;break;
      case 12:a.pressure.state=1000;a.chip.reject=0xe000;a.samples(1);break;
    }
    a.chip.calibrate();
    assert(!a.chip.pending && !a.chip.sent(0x362f));
  }
  for (int reason=0; reason<8; ++reason) {
    Lab a; a.ref.state=420;
    a.on.state=true; a.boot();a.samples(8);
    if(reason==0)a.chip.reject=0x3f86;
    if(reason==1)a.chip.reject=0x362f;
    if(reason==2)a.chip.no_result=true;
    if(reason==3)a.chip.correction=0xffff;
    if(reason==7)a.tick(34800);
    a.chip.calibrate();
    if(reason==0)a.chip.reject=0;
    if(reason==4)a.ref.state=480;
    if(reason==5)a.on.state=false;
    if(reason==6)a.target.state=505;
    a.chip.next(510);
    if(reason==0)a.chip.next(510);
    if(reason>=1 && reason<=3) {
      assert(a.chip.sent(0x362f,420)==1);
      a.chip.next(410);
      assert(a.frc.has(reason==3 ? "rejected" : "unconfirmed"));
      if(reason!=3){a.chip.next(3000);a.chip.next(510);}
    } else assert(!a.chip.sent(0x362f));
    assert(a.chip.running);
    a.chip.calibrate();assert(!a.chip.pending);
  }
  {
    Lab a; a.chip.reject=0x21ac; a.boot(); a.chip.reject=0;
    a.chip.next(1000);a.chip.next(510);assert(a.chip.running);
    a.chip.reading=400;a.samples(7);a.chip.reading=430;a.samples(1);
    a.press();a.chip.next(410);assert(a.chip.sent(0x362f)==1);
  }
  {
    Lab a;a.chip.reject=0x21ac;a.boot();a.chip.next(1000);a.chip.next(510);a.chip.next(1000);a.chip.next(510);
    assert(!a.chip.failed && a.chip.pending && a.asc.has("unconfirmed"));
    a.chip.reject=0; a.chip.next(3000); a.chip.next(510);
    assert(a.chip.running && !a.chip.failed);
  }
  // Test both a command that never arrived and one accepted without ACK.
  for (bool lost : {false,true}) {
    for (int path=0;path<3;++path) {
      Lab a;
      if (path) {a.boot(); a.samples(8);}
      (lost ? a.chip.lost_ack : a.chip.reject) = 0x3f86;
      if (!path) {a.chip.running=true; a.chip.setup(); a.chip.next(1000);}
      if (path==1) {a.on.state=true; a.target.state=505; a.tick(10); a.tick(5000);}
      if (path==2) a.chip.calibrate();
      const auto starts=a.chip.sent(0x21ac);
      assert(a.chip.running==!lost);
      a.chip.reject=a.chip.lost_ack=0;
      a.chip.next(510);
      assert(!a.chip.running && a.chip.sent(0x21ac)==starts);
      a.chip.calibrate(); a.chip.update();
      a.chip.next(510);
      assert(!a.chip.failed && a.chip.running && a.chip.sent(0x21ac)==starts+1);
      assert(a.chip.sent(0x3f86)==(path ? 3u : 2u));
      assert(!a.chip.sent(0x362f) && a.chip.sent(0x243a)==(path==1 ? 1u : 0u));
      a.chip.calibrate(); assert(!a.chip.pending);
      a.samples(2); assert(a.chip.running && !a.chip.pending);
    }
    for (int path=0;path<3;++path) {
      Lab a;
      if (path) {a.boot(); a.samples(8);}
      (lost ? a.chip.lost_ack : a.chip.reject) = 0x21ac;
      if (!path) a.boot();
      if (path==1) {a.on.state=true; a.target.state=505; a.tick(10); a.tick(5000); a.chip.next(510);}
      if (path==2) {a.press(); a.chip.next(410);}
      assert(a.chip.running==lost);
      a.chip.reject=a.chip.lost_ack=0;
      const auto starts=a.chip.sent(0x21ac);
      a.chip.next(1000);
      assert(!a.chip.running && a.chip.sent(0x21ac)==starts);
      a.chip.next(510);
      assert(a.chip.running && !a.chip.failed && a.chip.sent(0x21ac)==starts+1);
      assert(a.chip.sent(0x362f)==(path==2 ? 1u : 0u));
      assert(a.chip.sent(0x243a)==(path==1 ? 1u : 0u));
      a.chip.calibrate(); assert(!a.chip.pending);
    }
  }
  for(int path=0;path<3;++path) {
    Lab a;
    if(path){a.boot();a.samples(8);}
    a.chip.reject=0x3f86;
    if(!path){a.chip.setup();a.chip.next(1000);}
    if(path==1){a.on.state=true;a.tick(100);a.tick(5000);}
    if(path==2)a.chip.calibrate();
    for(int i=0;i<3;i++)a.chip.next(510);
    assert(!a.chip.failed && a.chip.pending && !a.chip.sent(0x362f));
    assert(a.chip.sent(0x21ac)==(path ? 1u : 0u));
    a.chip.next(3000); for(int i=0;i<3;i++)a.chip.next(510);
    assert(!a.chip.measurement_started() && a.asc.has("unconfirmed"));
    a.chip.reject=0; a.on.state=true; a.target.state=480;
    a.chip.next(6000); a.chip.next(510); a.samples(2);
    assert(a.chip.running && !a.chip.failed && !a.chip.pending && a.chip.target==480 && !a.chip.sent(0x362f));
  }
  for (int mode=0;mode<4;mode++) {
    Lab a(true); a.on.state=true; a.target.state=450; a.pressure.state=1013;
    a.boot(); a.samples(8); a.press(); a.chip.next(410);
    assert(a.frc.has("FRC confirmed"));
    a.chip.calibrate(); assert(a.frc.has("Blocked") && a.frc.has("FRC confirmed"));
    if(mode==0) {a.chip.running=false;a.chip.target=400;a.chip.asc=false;}
    if(mode==1)a.chip.ready=0;
    if(mode==2)a.chip.fail_read=0xec05;
    if(mode==3)a.chip.reading=0;
    const auto pubs=a.co2.publications;
    for(int cycle=0;cycle<3;cycle++){
      a.tick(30000);a.pressure.publish_state(1013);a.chip.update();
      if(mode==1)a.tick(2000);
      if(cycle<2)assert(a.chip.measurement_started() && !a.chip.pending);
    }
    assert(!a.chip.measurement_started() && a.asc.has("unconfirmed"));
    assert(a.co2.publications==pubs && a.frc.has("FRC confirmed"));
    a.chip.calibrate();a.chip.update();a.chip.ready=1;a.chip.fail_read=0;a.chip.reading=425;
    a.target.state=512; a.chip.next(3000); a.chip.next(510);
    assert(a.chip.running && a.chip.asc && a.chip.target==512 && a.chip.sent(0xe000,1013)>=2);
    a.samples(8);assert(a.frc.has("Stable") && a.frc.has("FRC confirmed"));
    assert(!a.chip.failed && a.chip.sent(0x362f)==1 && !a.chip.pending);
  }
  {
    Lab a;a.boot();a.chip.reading=0;
    for(int n=0;n<4;n++){a.tick(2000);a.chip.update();}
    assert(!a.co2.publications && !a.temp.publications && !a.rh.publications && !a.chip.pending);
    a.samples(1);a.chip.reading=430;a.samples(1);
    assert(a.co2.publications==1 && a.chip.sent(0x3f86)==1);
  }
  for(int fault : {0x3682,0x241d,0x2427}) {
    Lab a;a.chip.fail_read=fault;a.chip.lost_ack=fault;a.boot();
    for(unsigned wait : {3000u,6000u,12000u,24000u,48000u,60000u,60000u}){
      assert(!a.chip.measurement_started() && !a.chip.failed);
      a.chip.next(wait);a.chip.next(510);
    }
    a.chip.fail_read=a.chip.lost_ack=0;a.chip.next(60000);a.chip.next(510);
    a.samples(1); assert(a.chip.measurement_started() && a.co2.publications==1);
    a.chip.running=false;a.samples(3);assert(a.chip.wait==3000);
  }
  // A lost SET_TARGET ACK says nothing about whether the value was stored.
  // The fake bus also checks the 1 ms wait before the second GET_TARGET.
  for (int fault=0;fault<5;fault++) {
    Lab a;a.on.state=true;a.target.state=490;
    a.chip.lost_ack=fault==0 ? 0x2416 : 0x243a;
    if(fault==2)a.chip.ignore_target=true;
    if(fault==3)a.chip.target_read_failure=2;
    if(fault==4)a.chip.reject=0x243a;
    a.boot();
    assert(a.chip.running && !a.chip.pending);
    if(!fault){assert(a.asc.has("mode unconfirmed") && a.chip.target_reads==0);continue;}
    assert(a.chip.target_reads==2 && a.chip.sent(0x243a)==1);
    assert(a.asc.has(fault==1 ? "target confirmed" : fault==3 ? "target unconfirmed" : "readback mismatch"));
    a.samples(10);assert(a.chip.sent(0x3f86)==1 && !a.chip.pending && a.chip.sent(0x243a)==1);
  }
  for(int mode=0;mode<8;mode++){
    Lab a(true); a.pressure.state=1013;a.boot();a.samples(8);assert(a.frc.has("Stable"));
    if(mode==0){a.tick(76000);a.chip.update();a.chip.calibrate();assert(!a.chip.pending);}
    if(mode==1){a.pressure.publish_state(NAN);a.samples(12);}
    if(mode==2){a.pressure.publish_state(980);a.samples(8);}
    if(mode==3){a.pressure.publish_state(699);a.samples(12);}
    if(mode==4){a.pressure.publish_state(1201);a.samples(12);}
    if(mode==5 || mode==6){
      a.chip.calibrate();a.pressure.state=mode==5 ? NAN : 980;
      a.chip.next(510);assert(a.chip.running && a.frc.has("Aborted"));
    }
    if(mode==7){a.pressure.publish_state(NAN);a.pressure.publish_state(1013);}
    a.chip.calibrate();assert(!a.chip.pending && !a.chip.sent(0x362f));
    a.pressure.publish_state(985);a.samples(1);
    for(int i=0;i<8;i++){a.pressure.state=i%2 ? 984.9f : 985.1f;a.samples(1);}
    assert(a.chip.sent(0xe000,985)==1 && a.frc.has("Stable"));
    a.press();a.chip.next(410);assert(a.chip.sent(0x362f)==1);
  }
  {
    Lab a(true);a.boot();a.samples(12);a.chip.calibrate();
    assert(!a.chip.pending && !a.chip.sent(0x362f));
    a.pressure.publish_state(1013);a.samples(8);a.chip.calibrate();assert(!a.chip.pending);
    a.samples(1);a.chip.calibrate();assert(a.chip.pending);a.chip.next(510);a.chip.next(410);
  }
  {
    Lab a; a.chip.period=60000; a.chip.first_frame=30000; a.boot();
    for(int t=0;t<120;t++)a.tick(500);
    assert(a.co2.publications==0);a.chip.update();
    assert(a.co2.publications==1);
  }
  // Shift both clocks independently, including 29, 61, 89, 121 s and a
  // first ordinary poll just too early to meet the 60 s V1 self-test.
  for (int phase : {0, 1000, 5000, 14000, 26000, 29000, 29900}) {
    for (int first : {29500,30000,30500,32000}) {
      Lab a(true);a.pressure.state=1013;a.chip.first_frame=first;a.boot();
      const uint32_t zero=a.chip.started;
      unsigned first_ok=0;
      for(int elapsed=0, index=0;elapsed<=392500;elapsed+=100) {
        now=zero+elapsed;
        if(elapsed%60000==0) a.pressure.publish_state(1013);
        if(elapsed%500==0)a.chip.watch();
        if(elapsed==phase+30000*index+(index%2 ? 2000 : 0)) {a.chip.update();++index;}
        if(a.co2.publications&&!first_ok)first_ok=now;
      }
      assert(first_ok>0 && first_ok<60000 && a.chip.sent(0x3f86)==1);
      assert(a.co2.publications>=11 && a.chip.ready_queries<=30);
      if(first==30000 && phase==29000)assert(a.frc.has("Stable"));
    }
  }
  for(int mode=0;mode<3;mode++) {
    Lab a;a.on.state=true;a.boot();a.samples(8);
    a.on.state=false;a.tick(100);a.tick(5000);
    if(mode==0)a.chip.reject=0x2416;
    if(mode==1)a.chip.fail_read=0x2313;
    if(mode==2)a.chip.asc_mismatch=true;
    a.chip.next(510);assert(a.asc.has("unconfirmed"));
    a.chip.calibrate();assert(!a.chip.sent(0x362f));
    a.chip.reject=a.chip.fail_read=0;a.chip.asc_mismatch=false;
    a.tick(14000);assert(!a.chip.pending);
    a.tick(1100);a.chip.next(510);
    assert(!a.chip.asc && a.asc.has("Off - confirmed") && a.chip.sent(0x2416,0)==2);
    a.samples(10);assert(a.frc.has("Stable") && a.chip.sent(0x3f86)==3);
  }
  for(int cause=0;cause<7;cause++) {
    Lab a;a.boot();a.samples(8);a.press();a.chip.next(410);a.samples(8);
    assert(a.frc.has("FRC confirmed"));
    if(cause==0)a.chip.reject=0x3f86;
    if(cause==1)a.chip.running=false;
    if(cause==2)a.chip.reading=520;
    if(cause==3)a.chip.fail_read=0x2318;
    a.chip.calibrate();
    if(cause==4)a.chip.asc=true;
    if(cause==5)a.chip.offset=0;
    if(cause==6)a.ref.state=480;
    if(cause!=1 && cause!=2)a.chip.next(510);
    if(cause==0){a.chip.reject=0;a.chip.next(510);}
    assert(a.chip.sent(0x362f)==1 && a.frc.has("aborted") && !a.frc.has("FRC confirmed"));
  }
  // Reference edits cancel FRC while STOP is outstanding. At the same
  // instant a reset erases the chip settings, including pressure.
  for (unsigned interval : {30000u,60000u}) for (int fault=0;fault<10;++fault) {
    Lab a(fault!=9);a.chip.period=interval;
    a.pressure.state=1013;a.on.state=fault!=1;a.target.state=475;a.boot();a.samples(8);
    assert(a.frc.has("Stable"));
    const auto offset=a.chip.offset;
    a.chip.calibrate();assert(a.chip.pending && !a.chip.running);
    a.chip.offset=0;a.chip.asc=!a.on.state;a.chip.target=400;
    a.ref.publish_state(500);
    if (fault==0)a.ref.publish_state(426);
    if (fault==2)a.on.publish_state(false);
    if (fault==3)a.target.publish_state(530);
    if (fault==4)a.pressure.publish_state(980);
    if (fault==5)a.chip.fail_read=0x2318;
    if (fault==6)a.chip.fail_read=0x2313;
    if (fault==7)a.chip.lost_ack=0x243a;
    if (fault==8)a.pressure.publish_state(NAN);
    a.chip.next(510);
    assert(a.frc.has("aborted") && !a.chip.sent(0x362f));
    if(fault==5){
      assert(!a.chip.running && a.asc.has("unconfirmed"));
      a.chip.fail_read=0;a.chip.next(3000);a.chip.next(510);
    }
    assert(a.chip.running && a.chip.offset==offset);
    if(fault==2 || fault==3) {
      assert(a.chip.sent(0x2416)==1 && a.asc.has("pending"));
      a.tick(4400);assert(!a.chip.pending);
      a.tick(600);a.chip.next(510);
    }
    assert(a.chip.asc==a.on.state);
    assert(a.chip.sent(0x2427,0)>=2);
    if(fault==6) {
      assert(a.asc.has("mode unconfirmed"));
      a.chip.calibrate();assert(!a.chip.sent(0x362f));
      a.chip.fail_read=0;a.tick(15000);a.chip.next(510);
    }
    if(a.on.state)assert(a.chip.target==a.target.state && a.asc.has("target confirmed"));
    else assert(a.asc.has("Off - confirmed") && a.chip.sent(0x243a)==(fault==1 ? 0u : 1u));
    if(fault==4)assert(a.chip.sent(0xe000,980)==1);
    else if(fault==8)assert(a.chip.sent(0xe000)==1);
    else if(fault==9)assert(!a.chip.sent(0xe000));
    else assert(a.chip.sent(0xe000,1013)>=2);
    a.chip.calibrate();assert(!a.chip.pending);
    a.samples(10);assert(!a.chip.sent(0x362f) && !a.chip.pending && a.frc.has("aborted"));
    assert(a.frc.has("Stable")==(fault!=8));
  }
  // The sensor silently lost all volatile settings just before an edit.
  for (int reason=0;reason<3;++reason) {
    Lab a(true);a.pressure.state=1013;a.on.state=true;a.target.state=480;a.boot();a.samples(8);
    const auto offset=a.chip.offset;
    a.chip.running=false;a.chip.offset=0;a.chip.asc=false;a.chip.target=400;
    a.on.publish_state(false);a.tick(5000);
    if(reason==1)a.on.publish_state(true);
    if(reason==2)a.chip.reject=0x241d;
    a.chip.next(510);
    if(reason==2) {
      assert(!a.chip.running && !a.chip.measurement_started());
      a.chip.reject=0;a.chip.next(3000);a.chip.next(510);
    }
    assert(a.chip.asc==(reason==1) && (reason!=1 || a.chip.target==480));
    assert(a.chip.running && a.chip.offset==offset && a.chip.sent(0xe000,1013)==2 && !a.chip.sent(0x362f));
    a.chip.calibrate();assert(!a.chip.sent(0x362f));
  }
  for(int mode=0;mode<5;mode++) {
    Lab a;a.boot();a.samples(8);a.chip.calibrate();
    if(mode==0){a.ref.publish_state(500);a.ref.publish_state(426);}
    if(mode==1){a.on.publish_state(true);a.on.publish_state(false);}
    if(mode==2)a.ref.publish_state(426);
    if(mode==3)a.target.publish_state(520); // target inactive
    if(mode==4){a.ref.publish_state(NAN);a.ref.publish_state(426);}
    a.chip.next(510);
    assert(a.chip.sent(0x362f)==((mode==2||mode==3)?1u:0u));
  }
  for(bool invalid_ready : {true,false}){
    Lab a;a.boot();a.samples(8);
    const auto n=a.co2.publications;
    if(invalid_ready)a.chip.ready=0xffff;else a.chip.reading=0xffff;
    a.samples(1);a.chip.calibrate();
    assert(a.co2.publications==n && a.temp.publications==n && !a.chip.sent(0x362f));
    if(invalid_ready)a.chip.ready=1;else a.chip.reading=420;
    a.samples(8);a.chip.ready=0xffff;a.chip.calibrate();assert(!a.chip.sent(0x362f));
  }
  {
    Lab a;a.chip.lost_ack=0x21ac;a.boot();a.chip.lost_ack=0;
    a.chip.next(1000);assert(!a.chip.measurement_started());a.chip.next(510);
    assert(now>3000 && now<10000 && a.chip.measurement_started());
  }
  for(int reason=0;reason<3;reason++) {
    Lab a;a.boot();a.samples(8);
    if(reason==0){a.on.publish_state(true);a.tick(5000);a.chip.next(510);}
    if(reason==1){a.press();a.chip.next(410);}
    if(reason==2){a.chip.running=false;a.samples(3);a.chip.next(3000);a.chip.next(510);}
    a.chip.first_frame=30000;
    const auto n=a.co2.publications, q=a.chip.ready_queries;
    for(int t=500;t<=34000;t+=500){
      now=a.chip.started+t;a.chip.watch();
      if(t==25000 || t==32500)a.chip.update();
    }
    assert(a.co2.publications==n+1 && a.chip.ready_queries==q+3);
    assert(a.chip.sent(0x362f)==(reason==1 ? 1u : 0u));
  }
  // POST: reset and A -> B -> C during STOP -> A just after START.
  for (unsigned interval : {30000u,60000u}) {
    Lab a(true);a.chip.period=interval;a.pressure.state=1013;
    a.on.state=true;a.target.state=480;a.boot();a.samples(8);
    const auto offset=a.chip.offset;
    a.chip.running=false;a.chip.offset=0;a.chip.asc=false;a.chip.target=400;
    a.target.publish_state(510);a.tick(5000);a.target.publish_state(540);
    a.chip.next(510);assert(a.chip.running && a.chip.offset==offset);
    assert(a.chip.sent(0xe000,1013)==2 && a.chip.sent(0x2416)==1);
    a.target.publish_state(480);
    assert(!a.asc.has("target confirmed") && a.asc.has("pending"));
    a.chip.calibrate();assert(a.frc.has("unconfirmed") && !a.chip.sent(0x362f));
    a.tick(4999);assert(!a.chip.pending && a.chip.target==400);
    a.tick(1);a.chip.next(510);
    assert(a.chip.target==480 && a.chip.asc && a.asc.has("target confirmed"));
    assert(a.chip.sent(0x243a,480)==2 && a.chip.sent(0x243a)==2);
    a.samples(9);assert(a.frc.has("Stable") && !a.chip.sent(0x362f));
  }

  // POST: a new target during a manual stop must still settle for five seconds.
  for (unsigned interval : {30000u,60000u}) for(int fault=0;fault<4;fault++) {
    Lab a(true);a.chip.period=interval;a.pressure.state=1013;
    a.on.state=true;a.target.state=480;a.boot();a.samples(8);const auto offset=a.chip.offset;
    if(fault==3)a.chip.lost_ack=0x3f86;
    a.chip.calibrate();a.chip.offset=0;a.chip.target=400;a.chip.asc=false;
    a.chip.lost_ack=0;a.target.publish_state(510);const auto edit=now;
    if(fault==1)a.target.publish_state(480);
    if(fault==2)a.on.publish_state(false);
    a.chip.next(510);
    if(fault==3)a.chip.next(510);
    assert(a.chip.running && a.chip.offset==offset && a.chip.sent(0xe000,1013)==2);
    assert(!a.chip.sent(0x362f) && a.frc.has("aborted"));
    if(fault==1){assert(a.chip.target==480 && a.asc.has("target confirmed"));continue;}
    assert(a.chip.sent(0x2416)==1 && a.chip.sent(0x243a)==1);
    a.chip.calibrate();assert(a.frc.has("unconfirmed") && a.frc.has("aborted"));
    a.tick(4999-(now-edit));assert(!a.chip.pending);
    a.tick(1);a.chip.next(510);
    if(fault==2)assert(!a.chip.asc && a.asc.has("Off - confirmed") && a.chip.sent(0x243a)==1);
    else assert(a.chip.asc && a.chip.target==510 && a.asc.has("target confirmed"));
    assert(!a.chip.sent(0x362f));
  }

  // POST: missing FRC result, lost ACK and rejected write all invalidate chip state.
  for (unsigned interval : {30000u,60000u}) for(int fault=0;fault<4;fault++) {
    Lab a(true);a.chip.period=interval;a.pressure.state=1013;
    a.on.state=true;a.target.state=480;a.boot();a.samples(8);
    const auto offset=a.chip.offset;
    if(fault==0 || fault==3)a.chip.no_result=true;
    if(fault==1)a.chip.lost_ack=0x362f;
    if(fault==2)a.chip.reject=0x362f;
    a.press();a.chip.offset=0;a.chip.asc=false;a.chip.target=400;
    if(fault==3)a.target.publish_state(525);
    a.chip.next(410);
    assert(!a.chip.running && a.asc.has("unconfirmed") && a.frc.has("FRC unconfirmed"));
    a.chip.calibrate();a.chip.next(3000);a.chip.next(510);
    assert(a.chip.running && a.chip.offset==offset && a.chip.sent(0xe000,1013)==2);
    if(fault==3) {
      assert(a.chip.sent(0x2416)==1 && !a.chip.sent(0x243a,525));
      a.tick(1500);a.chip.next(510);
    }
    assert(a.chip.asc && a.chip.target==a.target.state && a.asc.has("target confirmed"));
    a.samples(12);assert(a.frc.has("Stable") && a.frc.has("FRC unconfirmed"));
    assert(a.chip.sent(0x362f)==1 && !a.chip.pending);
  }

  // POST: the upper representable offset is 65535, never 65536.
  {
    Lab a;a.chip.set_offset(175.0f*65535.0f/65536.0f);a.boot();assert(a.chip.offset==65535);
    Lab b;b.chip.set_offset(0.0f);b.boot();assert(b.chip.offset==0);
    Lab c;c.chip.set_offset(175.0f);c.chip.set_offset(NAN);c.chip.set_offset(-1.0f);c.boot();
    assert(c.chip.offset==static_cast<uint16_t>(10.0f*65536.0f/175.0f));
  }

  // POST: valid published CO2 may be outside the manual calibration window.
  for(unsigned ppm : {385u,399u,400u,5000u,5001u}) {
    Lab a;a.boot();a.chip.reading=ppm;a.samples(10);assert(a.co2.state==ppm);
    if(ppm==400 || ppm==5000){assert(a.frc.has("Stable"));continue;}
    assert(a.frc.has("400-5000 ppm"));
    a.chip.calibrate();assert(!a.chip.sent(0x362f) && a.frc.has("400-5000 ppm"));
    a.chip.reading=420;a.samples(1);assert(!a.frc.has("400-5000 ppm") && !a.frc.has("Stable"));
    a.samples(7);assert(a.frc.has("Stable") && !a.chip.sent(0x362f));
  }
  std::cout << "SCD41 boot, scheduling, readback, compensation and FRC scenarios passed\n";
}
