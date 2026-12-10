/*=============================================================================
   Copyright (c) 2026 Joel de Guzman

   Distributed under the MIT License [ https://opensource.org/licenses/MIT ]
=============================================================================*/
#include <clap_bridge/au.hpp>
#include "au_plugin.hpp"
#include <AudioToolbox/AudioToolbox.h>
#include <cctype>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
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

      // A code in an AudioComponents entry: four characters, or a number.
      OSType code_of(CFTypeRef v)
      {
         if (v && CFGetTypeID(v) == CFStringGetTypeID())
         {
            auto const s = to_string(static_cast<CFStringRef>(v));
            if (s.size() != 4)
               return 0;
            return OSType(std::uint8_t(s[0])) << 24
               | OSType(std::uint8_t(s[1])) << 16
               | OSType(std::uint8_t(s[2])) << 8
               | OSType(std::uint8_t(s[3]));
         }
         SInt64 n = 0;
         if (v && CFGetTypeID(v) == CFNumberGetTypeID()
            && CFNumberGetValue(static_cast<CFNumberRef>(v)
             , kCFNumberSInt64Type, &n))
            return OSType(n);
         return 0;
      }

      // The units a bundle's Info.plist lists, as descriptions.
      std::vector<AudioComponentDescription> units_of(
         std::filesystem::path const& bundle)
      {
         std::vector<AudioComponentDescription> units;
         auto const path = bundle.string();
         auto url = CFURLCreateFromFileSystemRepresentation(nullptr
          , reinterpret_cast<UInt8 const*>(path.c_str())
          , CFIndex(path.size()), true);
         if (!url)
            return units;
         auto b = CFBundleCreate(nullptr, url);
         CFRelease(url);
         if (!b)
            return units;

         auto list = CFBundleGetValueForInfoDictionaryKey(b
          , CFSTR("AudioComponents"));
         if (list && CFGetTypeID(list) == CFArrayGetTypeID())
         {
            auto array = static_cast<CFArrayRef>(list);
            for (CFIndex i = 0, n = CFArrayGetCount(array); i != n; ++i)
            {
               auto d = CFArrayGetValueAtIndex(array, i);
               if (CFGetTypeID(d) != CFDictionaryGetTypeID())
                  continue;
               auto dict = static_cast<CFDictionaryRef>(d);
               AudioComponentDescription u = {};
               u.componentType = code_of(
                  CFDictionaryGetValue(dict, CFSTR("type")));
               u.componentSubType = code_of(
                  CFDictionaryGetValue(dict, CFSTR("subtype")));
               u.componentManufacturer = code_of(
                  CFDictionaryGetValue(dict, CFSTR("manufacturer")));
               units.push_back(u);
            }
         }
         CFRelease(b);
         return units;
      }

      // A factory of some of the entries. The CLAP factory comes first,
      // so the functions find the rest from the pointer they are given.
      struct bundle_factory
      {
         clap_plugin_factory_t      clap;
         std::vector<entry*>        list;

         static bundle_factory const& self(clap_plugin_factory_t const* f)
         {
            return *reinterpret_cast<bundle_factory const*>(f);
         }
      };

      uint32_t bundle_count(clap_plugin_factory_t const* f)
      {
         return uint32_t(bundle_factory::self(f).list.size());
      }

      clap_plugin_descriptor_t const* bundle_descriptor(
         clap_plugin_factory_t const* f, uint32_t i)
      {
         auto const& list = bundle_factory::self(f).list;
         return i < list.size()? &list[i]->descriptor : nullptr;
      }

      clap_plugin_t const* bundle_create(clap_plugin_factory_t const* f
       , clap_host_t const* host, char const* id)
      {
         for (auto e : bundle_factory::self(f).list)
         {
            if (e->id == id)
               return make_plugin(host, &e->descriptor, e->component);
         }
         return nullptr;
      }
   }

   clap_plugin_factory_t const* factory()
   {
      return &the_factory;
   }

   clap_plugin_factory_t const* factory(std::filesystem::path const& bundle)
   {
      static std::mutex mutex;
      static std::map<std::string, std::unique_ptr<bundle_factory>> made;

      std::error_code ec;
      auto const key = std::filesystem::weakly_canonical(bundle, ec).string();
      std::lock_guard<std::mutex> lock(mutex);
      if (auto it = made.find(key); it != made.end())
         return it->second? &it->second->clap : nullptr;

      auto f = std::make_unique<bundle_factory>();
      f->clap = {bundle_count, bundle_descriptor, bundle_create};
      for (auto const& u : units_of(bundle))
      {
         for (auto& e : entries())
         {
            AudioComponentDescription d;
            if (AudioComponentGetDescription(e->component, &d) == noErr
               && d.componentType == u.componentType
               && d.componentSubType == u.componentSubType
               && d.componentManufacturer == u.componentManufacturer)
               f->list.push_back(e.get());
         }
      }
      if (f->list.empty())
         f.reset();
      auto& slot = made[key];
      slot = std::move(f);
      return slot? &slot->clap : nullptr;
   }
}
