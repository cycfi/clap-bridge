/*=============================================================================
   Copyright (c) 2026 Joel de Guzman

   Distributed under the MIT License [ https://opensource.org/licenses/MIT ]
=============================================================================*/
// The bridge as a .clap: its factory lists the Audio Units installed on
// this machine, so a CLAP host loads them as it loads any CLAP plugin.
#include <clap_bridge/au.hpp>
#include <cstring>

namespace
{
   bool init(char const*) { return true; }
   void deinit() {}

   void const* get_factory(char const* id)
   {
      if (!std::strcmp(id, CLAP_PLUGIN_FACTORY_ID))
         return cycfi::clap_bridge::au::factory();
      return nullptr;
   }
}

extern "C" CLAP_EXPORT clap_plugin_entry_t const clap_entry = {
   CLAP_VERSION_INIT, init, deinit, get_factory
};
