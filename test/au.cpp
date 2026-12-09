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
   on.add(10, 0x90, 60, 100);
   event_list off;
   off.add(100, 0x80, 60, 0);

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
