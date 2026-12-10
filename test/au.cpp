/*=============================================================================
   Copyright (c) 2026 Joel de Guzman

   Distributed under the MIT License [ https://opensource.org/licenses/MIT ]
=============================================================================*/
// The bridge against the CLAP build of the same plugin: QPlug's Gain and
// Dexter, each built as an AU and as a CLAP, run side by side with the
// same input must give the same output.
#define CATCH_CONFIG_MAIN
#include <infra/catch.hpp>
#include <clap_bridge/au.hpp>
#include "runner.hpp"
#include <CoreFoundation/CoreFoundation.h>
#include <cmath>
#include <cstring>

namespace bridge = cycfi::clap_bridge;
using bridge::test::event_list;
using bridge::test::runner;

namespace
{
   constexpr double sps = 48000;
   constexpr uint32_t frames = 256;

   auto clap_dir = std::filesystem::path{CLAP_DIR};

   clap_plugin_factory_t const* clap_factory(char const* name)
   {
      return bridge::test::load(clap_dir / (std::string{name} + ".clap"));
   }

   // A sine on each channel, a different one per channel.
   void sine(runner& r, uint32_t block)
   {
      for (std::size_t ch = 0; ch != r.in().size(); ++ch)
      {
         for (uint32_t i = 0; i != frames; ++i)
         {
            auto const t = double(block * frames + i) / sps;
            auto const w = 2 * M_PI * 440 * (ch + 1);
            r.in()[ch][i] = float(0.5 * std::sin(w * t));
         }
      }
   }
}

TEST_CASE("The factory lists the Audio Units, effects and instruments")
{
   auto f = bridge::au::factory();
   REQUIRE(f->get_plugin_count(f) > 0);

   auto gain = bridge::test::find(f, "QPlug Gain");
   REQUIRE(!gain.empty());
   CHECK(gain.rfind("au.aufx.", 0) == 0);

   auto dexter = bridge::test::find(f, "Dexter");
   REQUIRE(!dexter.empty());
   CHECK(dexter.rfind("au.aumu.", 0) == 0);

   for (uint32_t i = 0; i != f->get_plugin_count(f); ++i)
   {
      auto d = f->get_plugin_descriptor(f, i);
      if (std::strcmp(d->name, "Dexter") == 0)
      {
         CHECK(std::strcmp(d->features[0]
          , CLAP_PLUGIN_FEATURE_INSTRUMENT) == 0);
         CHECK(d->vendor[0] != '\0');
      }
   }
}

TEST_CASE("An effect through the bridge sounds as its CLAP build does")
{
   auto f = bridge::au::factory();
   runner au{f, bridge::test::find(f, "QPlug Gain"), sps, frames};
   REQUIRE(au.ok());

   auto cf = clap_factory("QPlug Gain");
   REQUIRE(cf);
   runner clap{cf, bridge::test::find(cf, "QPlug Gain"), sps, frames};
   REQUIRE(clap.ok());

   REQUIRE(!au.in().empty());
   REQUIRE(!clap.in().empty());

   float peak = 0;
   for (uint32_t b = 0; b != 8; ++b)
   {
      sine(au, b);
      sine(clap, b);
      REQUIRE(au.run());
      REQUIRE(clap.run());
      for (uint32_t i = 0; i != frames; ++i)
      {
         CHECK(au.out()[0][i] == Approx(clap.out()[0][i]).margin(1e-6));
         peak = std::max(peak, std::abs(au.out()[0][i]));
      }
   }
   CHECK(peak > 0.1f);
}

TEST_CASE("An instrument through the bridge plays as its CLAP build does")
{
   auto f = bridge::au::factory();
   runner au{f, bridge::test::find(f, "Dexter"), sps, frames};
   REQUIRE(au.ok());
   CHECK(au.in().empty());

   auto cf = clap_factory("Dexter");
   REQUIRE(cf);
   runner clap{cf, bridge::test::find(cf, "Dexter"), sps, frames};
   REQUIRE(clap.ok());

   auto notes = static_cast<clap_plugin_note_ports_t const*>(
      au.plugin()->get_extension(au.plugin(), CLAP_EXT_NOTE_PORTS));
   REQUIRE(notes);
   CHECK(notes->count(au.plugin(), true) == 1);

   event_list on;
   on.midi(10, 0x90, 60, 100);
   event_list off;
   off.midi(100, 0x80, 60, 0);

   float peak = 0;
   std::size_t differ = 0;
   for (uint32_t b = 0; b != 16; ++b)
   {
      auto e = b == 0? &on : b == 8? &off : nullptr;
      REQUIRE(au.run(e));
      REQUIRE(clap.run(e));
      for (std::size_t ch = 0; ch != au.out().size(); ++ch)
      {
         for (uint32_t i = 0; i != frames; ++i)
         {
            auto const a = au.out()[ch][i];
            auto const c = clap.out()[ch][i];
            differ += std::abs(a - c) > 1e-5f;
            peak = std::max(peak, std::abs(a));
         }
      }
   }
   CHECK(peak > 0.01f);
   CHECK(differ == 0);
}

TEST_CASE("The bridge as a .clap gives the same factory")
{
   auto f = bridge::test::load(BRIDGE_CLAP);
   REQUIRE(f);
   CHECK(f->get_plugin_count(f) == bridge::au::factory()->get_plugin_count(
      bridge::au::factory()));
   CHECK(!bridge::test::find(f, "QPlug Gain").empty());
}

namespace
{
   // The two plugins' parameters, one by one, and their values as text.
   void same_parameters(runner& a, runner& b)
   {
      auto pa = a.ext<clap_plugin_params_t>(CLAP_EXT_PARAMS);
      auto pb = b.ext<clap_plugin_params_t>(CLAP_EXT_PARAMS);
      REQUIRE(pa);
      REQUIRE(pb);
      auto const n = pa->count(a.plugin());
      REQUIRE(n > 0);
      REQUIRE(n == pb->count(b.plugin()));

      for (uint32_t i = 0; i != n; ++i)
      {
         clap_param_info_t ia, ib;
         REQUIRE(pa->get_info(a.plugin(), i, &ia));
         REQUIRE(pb->get_info(b.plugin(), i, &ib));
         INFO(ib.name);
         CHECK(ia.id == ib.id);
         CHECK(std::string{ia.name} == ib.name);
         CHECK(ia.min_value == ib.min_value);
         CHECK(ia.max_value == ib.max_value);
         CHECK(ia.default_value == ib.default_value);
         // An AU says a parameter is an enum only by listing its value
         // names, which clap-wrapper's units do not.
         auto const mask = ~uint32_t(CLAP_PARAM_IS_ENUM);
         CHECK((ia.flags & mask) == (ib.flags & mask));

         double va, vb;
         REQUIRE(pa->get_value(a.plugin(), ia.id, &va));
         REQUIRE(pb->get_value(b.plugin(), ib.id, &vb));
         CHECK(va == vb);

         char ta[64], tb[64];
         REQUIRE(pa->value_to_text(a.plugin(), ia.id, va, ta, sizeof(ta)));
         REQUIRE(pb->value_to_text(b.plugin(), ib.id, vb, tb, sizeof(tb)));
         CHECK(std::string{ta} == tb);

         double back_a = 0, back_b = 0;
         auto const ok_a = pa->text_to_value(a.plugin(), ia.id, ta, &back_a);
         auto const ok_b = pb->text_to_value(b.plugin(), ib.id, tb, &back_b);
         CHECK(ok_a == ok_b);
         if (ok_a && ok_b)
            CHECK(back_a == Approx(back_b).margin(0.05));
      }
   }

   constexpr clap_id volume = 1;    // QPlug Gain's only parameter
}

TEST_CASE("Parameters through the bridge are the CLAP build's")
{
   auto f = bridge::au::factory();
   for (auto name : {"QPlug Gain", "Dexter"})
   {
      runner au{f, bridge::test::find(f, name), sps, frames};
      auto cf = clap_factory(name);
      REQUIRE(cf);
      runner clap{cf, bridge::test::find(cf, name), sps, frames};
      REQUIRE(au.ok());
      REQUIRE(clap.ok());
      same_parameters(au, clap);
   }
}

TEST_CASE("A parameter change sounds as it does in the CLAP build")
{
   auto f = bridge::au::factory();
   runner au{f, bridge::test::find(f, "QPlug Gain"), sps, frames};
   auto cf = clap_factory("QPlug Gain");
   runner clap{cf, bridge::test::find(cf, "QPlug Gain"), sps, frames};
   REQUIRE(au.ok());
   REQUIRE(clap.ok());

   event_list change;
   change.param(100, volume, -12.0);

   // Gain glides to its new level; by the last block it is there.
   constexpr uint32_t blocks = 64;
   float before = 0, after = 0;
   std::size_t differ = 0;
   for (uint32_t b = 0; b != blocks; ++b)
   {
      sine(au, b);
      sine(clap, b);
      auto e = b == 2? &change : nullptr;
      REQUIRE(au.run(e));
      REQUIRE(clap.run(e));
      for (uint32_t i = 0; i != frames; ++i)
      {
         differ += std::abs(au.out()[0][i] - clap.out()[0][i]) > 1e-6f;
         auto const x = std::abs(au.out()[0][i]);
         if (b < 2)
            before = std::max(before, x);
         if (b == blocks - 1)
            after = std::max(after, x);
      }
   }
   CHECK(differ == 0);
   CHECK(after == Approx(before * 0.2512f).epsilon(0.02));   // -12 dB

   double v;
   au.ext<clap_plugin_params_t>(CLAP_EXT_PARAMS)
      ->get_value(au.plugin(), volume, &v);
   CHECK(v == Approx(-12.0));
}

TEST_CASE("A state saved through the bridge loads back")
{
   // Apple's AUDelay: on every Mac, and its state is the AU SDK's own.
   constexpr clap_id feedback = 2;
   auto f = bridge::au::factory();
   runner au{f, bridge::test::find(f, "AUDelay"), sps, frames};
   REQUIRE(au.ok());
   auto params = au.ext<clap_plugin_params_t>(CLAP_EXT_PARAMS);
   auto state = au.ext<clap_plugin_state_t>(CLAP_EXT_STATE);
   REQUIRE(params);
   REQUIRE(state);

   auto set = [&](double v)
   {
      event_list e;
      e.param(0, feedback, v);
      bridge::test::event_sink drop;
      params->flush(au.plugin(), &e.list, &drop.list);
   };
   auto get = [&]
   {
      double v = 0;
      params->get_value(au.plugin(), feedback, &v);
      return v;
   };

   set(30.0);
   CHECK(get() == Approx(30.0));
   bridge::test::ostream saved;
   REQUIRE(state->save(au.plugin(), &saved.stream));
   REQUIRE(!saved.bytes.empty());

   set(-20.0);
   CHECK(get() == Approx(-20.0));

   auto const rescans = bridge::test::calls().rescans;
   auto const flushes = bridge::test::calls().flushes;
   bridge::test::istream in{saved.bytes};
   REQUIRE(state->load(au.plugin(), &in.stream));
   CHECK(get() == Approx(30.0));
   CHECK(bridge::test::calls().rescans == rescans + 1);

   // The unit tells its listeners of the load; the host is asked to
   // flush and hears the value with the next block.
   CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false);
   CHECK(bridge::test::calls().flushes > flushes);

   bridge::test::event_sink sink;
   REQUIRE(au.run(nullptr, &sink));
   bool heard = false;
   for (auto const& e : sink.events)
   {
      if (e.header.type == CLAP_EVENT_PARAM_VALUE
         && e.param.param_id == feedback)
         heard = e.param.value == Approx(30.0);
   }
   CHECK(heard);

   bridge::test::istream bad{{'x', 'y', 'z'}};
   CHECK(!state->load(au.plugin(), &bad.stream));
}

TEST_CASE("A bundle's factory lists the units in it")
{
   auto const components = std::filesystem::path{std::getenv("HOME")}
      / "Library/Audio/Plug-Ins/Components";

   auto gain = bridge::au::factory(components / "QPlug Gain.component");
   REQUIRE(gain);
   REQUIRE(gain->get_plugin_count(gain) == 1);
   CHECK(std::string{gain->get_plugin_descriptor(gain, 0)->name}
      == "QPlug Gain");
   CHECK(bridge::au::factory(components / "QPlug Gain.component") == gain);

   // Apple's own bundle holds many, AUDelay among them, and none of its
   // file and codec components.
   auto const system = std::filesystem::path{"/System/Library/Components"};
   auto apple = bridge::au::factory(system / "CoreAudio.component");
   REQUIRE(apple);
   CHECK(apple->get_plugin_count(apple) > 5);
   CHECK(!bridge::test::find(apple, "AUDelay").empty());
   CHECK(bridge::test::find(apple, "QPlug Gain").empty());

   runner delay{apple, bridge::test::find(apple, "AUDelay"), sps, frames};
   CHECK(delay.ok());

   CHECK(!bridge::au::factory(system / "AppleScript.component"));
   CHECK(!bridge::au::factory("/nowhere/at/all.component"));
}
