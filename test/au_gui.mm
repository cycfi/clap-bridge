/*=============================================================================
   Copyright (c) 2026 Joel de Guzman

   Distributed under the MIT License [ https://opensource.org/licenses/MIT ]
=============================================================================*/
// The editor through the bridge: Apple's AUDelay and QPlug Gain's AU, in
// a window of the test's own, off screen.
#define CATCH_CONFIG_RUNNER
#include <infra/catch.hpp>
#include <clap_bridge/au.hpp>
#include "runner.hpp"
#import <AppKit/AppKit.h>

namespace bridge = cycfi::clap_bridge;
using bridge::test::runner;

int main(int argc, char* argv[])
{
   @autoreleasepool
   {
      [NSApplication sharedApplication];
      return Catch::Session().run(argc, argv);
   }
}

TEST_CASE("A unit's editor goes into the host's view and out again")
{
   auto f = bridge::au::factory();
   for (auto name : {"AUDelay", "QPlug Gain"})
   {
      INFO(name);
      runner au{f, bridge::test::find(f, name), 48000, 256};
      REQUIRE(au.ok());
      auto p = au.plugin();
      auto gui = au.ext<clap_plugin_gui_t>(CLAP_EXT_GUI);
      REQUIRE(gui);

      CHECK(gui->is_api_supported(p, CLAP_WINDOW_API_COCOA, false));
      CHECK(!gui->is_api_supported(p, CLAP_WINDOW_API_COCOA, true));
      CHECK(!gui->is_api_supported(p, CLAP_WINDOW_API_X11, false));

      REQUIRE(gui->create(p, CLAP_WINDOW_API_COCOA, false));
      uint32_t w = 0, h = 0;
      REQUIRE(gui->get_size(p, &w, &h));
      CHECK(w > 0);
      CHECK(h > 0);

      NSWindow* window = [[NSWindow alloc]
         initWithContentRect:NSMakeRect(-10000, -10000, w, h)
         styleMask:NSWindowStyleMaskBorderless
         backing:NSBackingStoreBuffered defer:NO];
      window.releasedWhenClosed = NO;     // ARC owns it
      NSView* parent = window.contentView;

      clap_window_t cw = {CLAP_WINDOW_API_COCOA, {}};
      cw.cocoa = (__bridge void*) parent;
      REQUIRE(gui->set_parent(p, &cw));
      REQUIRE(parent.subviews.count == 1);
      NSView* view = parent.subviews[0];
      CHECK(gui->show(p));
      CHECK(!view.hidden);

      // A size the host gives is not told back; one the view takes is.
      auto& calls = bridge::test::calls();
      auto const resizes = calls.resizes;
      CHECK(gui->set_size(p, w + 10, h + 10));
      CHECK(view.frame.size.width == w + 10);
      CHECK(calls.resizes == resizes);
      [view setFrameSize:NSMakeSize(w + 20, h + 30)];
      CHECK(calls.resizes == resizes + 1);
      CHECK(calls.width == w + 20);
      CHECK(calls.height == h + 30);

      CHECK(gui->hide(p));
      CHECK(view.hidden);
      gui->destroy(p);
      CHECK(parent.subviews.count == 0);
      CHECK(!gui->get_size(p, &w, &h));
      [window close];
   }
}
