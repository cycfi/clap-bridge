/*=============================================================================
   Copyright (c) 2026 Joel de Guzman

   Distributed under the MIT License [ https://opensource.org/licenses/MIT ]
=============================================================================*/
#include "au_plugin.hpp"
#import <AppKit/AppKit.h>
#import <AudioToolbox/AUCocoaUIView.h>
#import <CoreAudioKit/AUGenericView.h>
#include <cstring>

namespace cycfi::clap_bridge::au
{
   namespace
   {
      // The unit's own Cocoa view: the first factory class it publishes
      // that makes one.
      NSView* custom_view(AudioUnit unit)
      {
         UInt32 size = 0;
         Boolean writable = false;
         if (AudioUnitGetPropertyInfo(unit, kAudioUnitProperty_CocoaUI
            , kAudioUnitScope_Global, 0, &size, &writable) != noErr
            || size < sizeof(AudioUnitCocoaViewInfo))
            return nil;

         std::vector<char> buf(size);
         auto info = reinterpret_cast<AudioUnitCocoaViewInfo*>(buf.data());
         if (AudioUnitGetProperty(unit, kAudioUnitProperty_CocoaUI
            , kAudioUnitScope_Global, 0, info, &size) != noErr)
            return nil;

         auto const classes = (size - sizeof(CFURLRef)) / sizeof(CFStringRef);
         NSURL* url = (__bridge_transfer NSURL*)
            info->mCocoaAUViewBundleLocation;
         NSMutableArray* names = [NSMutableArray array];
         for (std::size_t i = 0; i != classes; ++i)
         {
            [names addObject:(__bridge_transfer NSString*)
               info->mCocoaAUViewClass[i]];
         }

         NSBundle* bundle = url? [NSBundle bundleWithURL:url] : nil;
         for (NSString* name in names)
         {
            Class c = [bundle classNamed:name];
            if (!c || ![c conformsToProtocol:@protocol(AUCocoaUIBase)])
               continue;
            id<AUCocoaUIBase> factory = [[c alloc] init];
            NSView* view = [factory uiViewForAudioUnit:unit
               withSize:NSZeroSize];
            if (view)
               return view;
         }
         return nil;
      }

      NSView* view_of(void* v)
      {
         return (__bridge NSView*) v;
      }
   }

   bool plugin::gui_is_api_supported(clap_plugin_t const*, char const* api
    , bool floating)
   {
      return !floating && !std::strcmp(api, CLAP_WINDOW_API_COCOA);
   }

   bool plugin::gui_get_preferred_api(clap_plugin_t const*, char const** api
    , bool* floating)
   {
      *api = CLAP_WINDOW_API_COCOA;
      *floating = false;
      return true;
   }

   // The view tells the host when it changes size itself; a size the host
   // gave it is not told back.
   bool plugin::gui_create(clap_plugin_t const* p, char const* api
    , bool floating)
   {
      auto& s = self(p);
      if (s._view || !gui_is_api_supported(p, api, floating))
         return false;

      NSView* view = custom_view(s._unit);
      if (!view)
         view = [[AUGenericView alloc] initWithAudioUnit:s._unit];
      if (!view)
         return false;

      view.postsFrameChangedNotifications = YES;
      auto* ps = &s;
      id observer = [[NSNotificationCenter defaultCenter]
         addObserverForName:NSViewFrameDidChangeNotification
         object:view queue:nil usingBlock:^(NSNotification*)
         {
            if (ps->_sizing || !ps->_host_gui || !ps->_view)
               return;
            auto const size = view_of(ps->_view).frame.size;
            ps->_host_gui->request_resize(ps->_host
             , uint32_t(size.width), uint32_t(size.height));
         }];

      s._view = (__bridge_retained void*) view;
      s._view_observer = (__bridge_retained void*) observer;
      return true;
   }

   void plugin::gui_destroy(clap_plugin_t const* p)
   {
      auto& s = self(p);
      if (s._view_observer)
      {
         id observer = (__bridge_transfer id) s._view_observer;
         [[NSNotificationCenter defaultCenter] removeObserver:observer];
         s._view_observer = nullptr;
      }
      if (s._view)
      {
         NSView* view = (__bridge_transfer NSView*) s._view;
         s._view = nullptr;
         [view removeFromSuperview];
      }
   }

   bool plugin::gui_set_scale(clap_plugin_t const*, double)
   {
      return false;
   }

   bool plugin::gui_get_size(clap_plugin_t const* p, uint32_t* width
    , uint32_t* height)
   {
      auto& s = self(p);
      if (!s._view)
         return false;
      auto const size = view_of(s._view).frame.size;
      *width = uint32_t(size.width);
      *height = uint32_t(size.height);
      return true;
   }

   bool plugin::gui_can_resize(clap_plugin_t const*)
   {
      return false;
   }

   bool plugin::gui_get_resize_hints(clap_plugin_t const*
    , clap_gui_resize_hints_t*)
   {
      return false;
   }

   bool plugin::gui_adjust_size(clap_plugin_t const* p, uint32_t* width
    , uint32_t* height)
   {
      return gui_get_size(p, width, height);
   }

   bool plugin::gui_set_size(clap_plugin_t const* p, uint32_t width
    , uint32_t height)
   {
      auto& s = self(p);
      if (!s._view)
         return false;
      s._sizing = true;
      [view_of(s._view) setFrameSize:NSMakeSize(width, height)];
      s._sizing = false;
      return true;
   }

   bool plugin::gui_set_parent(clap_plugin_t const* p
    , clap_window_t const* window)
   {
      auto& s = self(p);
      if (!s._view || !window || !window->cocoa)
         return false;
      NSView* parent = (__bridge NSView*) window->cocoa;
      NSView* view = view_of(s._view);
      [view setFrameOrigin:NSZeroPoint];
      [parent addSubview:view];
      return true;
   }

   bool plugin::gui_set_transient(clap_plugin_t const*, clap_window_t const*)
   {
      return false;
   }

   void plugin::gui_suggest_title(clap_plugin_t const*, char const*)
   {
   }

   bool plugin::gui_show(clap_plugin_t const* p)
   {
      auto& s = self(p);
      if (!s._view)
         return false;
      view_of(s._view).hidden = NO;
      return true;
   }

   bool plugin::gui_hide(clap_plugin_t const* p)
   {
      auto& s = self(p);
      if (!s._view)
         return false;
      view_of(s._view).hidden = YES;
      return true;
   }
}
