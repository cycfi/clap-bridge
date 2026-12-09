/*=============================================================================
   Copyright (c) 2026 Joel de Guzman

   Distributed under the MIT License [ https://opensource.org/licenses/MIT ]
=============================================================================*/
#include <clap_bridge/au.hpp>
#include "au_plugin.hpp"
#include <AudioToolbox/AudioToolbox.h>
#include <cctype>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace cycfi::clap_bridge::au
{
   namespace
   {
      // A four character code as text: its characters where all print,
      // else eight hex digits.
      std::string fourcc(OSType code)
      {
         char c[4] = {
            char(code >> 24), char(code >> 16), char(code >> 8), char(code)
         };
         bool printable = true;
         for (auto x : c)
            printable = printable && std::isprint(static_cast<unsigned char>(x))
               && x != ' ' && x != '.';
         if (printable)
            return std::string(c, 4);
         char hex[9];
         std::snprintf(hex, sizeof(hex), "%08X", unsigned(code));
         return hex;
      }

      std::string to_string(CFStringRef s)
      {
         if (!s)
            return {};
         char buf[512];
         if (CFStringGetCString(s, buf, sizeof(buf), kCFStringEncodingUTF8))
            return buf;
         return {};
      }

      // A unit as the factory lists it, with the strings its descriptor
      // points into.
      struct entry
      {
         AudioComponent             component;
         std::string                id, name, vendor, version;
         std::vector<char const*>   features;
         clap_plugin_descriptor_t   descriptor;
      };

      std::vector<std::unique_ptr<entry>>& entries()
      {
         static std::vector<std::unique_ptr<entry>> list;
         static bool const made = []
         {
            OSType const types[] = {
               kAudioUnitType_Effect
             , kAudioUnitType_MusicEffect
             , kAudioUnitType_MusicDevice
            };
            for (auto type : types)
            {
               AudioComponentDescription d = {};
               d.componentType = type;
               AudioComponent c = nullptr;
               while ((c = AudioComponentFindNext(c, &d)))
               {
                  AudioComponentDescription cd;
                  if (AudioComponentGetDescription(c, &cd) != noErr)
                     continue;

                  auto e = std::make_unique<entry>();
                  e->component = c;
                  e->id = "au." + fourcc(cd.componentType)
                     + "." + fourcc(cd.componentSubType)
                     + "." + fourcc(cd.componentManufacturer);

                  // "Manufacturer: Name"
                  CFStringRef cf = nullptr;
                  AudioComponentCopyName(c, &cf);
                  auto full = to_string(cf);
                  if (cf)
                     CFRelease(cf);
                  auto const colon = full.find(": ");
                  e->vendor = colon == std::string::npos?
                     "" : full.substr(0, colon);
                  e->name = colon == std::string::npos?
                     full : full.substr(colon + 2);

                  UInt32 v = 0;
                  AudioComponentGetVersion(c, &v);
                  e->version = std::to_string(v >> 16) + "."
                     + std::to_string((v >> 8) & 0xFF) + "."
                     + std::to_string(v & 0xFF);

                  if (type == kAudioUnitType_MusicDevice)
                     e->features = {CLAP_PLUGIN_FEATURE_INSTRUMENT};
                  else
                     e->features = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT};
                  e->features.push_back(nullptr);

                  e->descriptor = {
                     CLAP_VERSION_INIT
                   , e->id.c_str(), e->name.c_str(), e->vendor.c_str()
                   , "", "", "", e->version.c_str(), ""
                   , e->features.data()
                  };
                  list.push_back(std::move(e));
               }
            }
            return true;
         }();
         (void) made;
         return list;
      }

      uint32_t count(clap_plugin_factory_t const*)
      {
         return uint32_t(entries().size());
      }

      clap_plugin_descriptor_t const* descriptor(
         clap_plugin_factory_t const*, uint32_t i)
      {
         auto& list = entries();
         return i < list.size()? &list[i]->descriptor : nullptr;
      }

      clap_plugin_t const* create(clap_plugin_factory_t const*
       , clap_host_t const* host, char const* id)
      {
         for (auto& e : entries())
         {
            if (e->id == id)
               return make_plugin(host, &e->descriptor, e->component);
         }
         return nullptr;
      }

      clap_plugin_factory_t const the_factory = {count, descriptor, create};
   }

   clap_plugin_factory_t const* factory()
   {
      return &the_factory;
   }
}
