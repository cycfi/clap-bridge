/*=============================================================================
   Copyright (c) 2026 Joel de Guzman

   Distributed under the MIT License [ https://opensource.org/licenses/MIT ]
=============================================================================*/
#if !defined(CLAP_BRIDGE_AU_HPP_DECEMBER_10_2026)
#define CLAP_BRIDGE_AU_HPP_DECEMBER_10_2026

#include <clap/clap.h>
#include <filesystem>

namespace cycfi::clap_bridge::au
{
   ////////////////////////////////////////////////////////////////////////////
   // Audio Units as CLAP plugins
   //
   // The factory lists the AUv2 effects, music effects and instruments
   // installed on this machine, each as a CLAP plugin descriptor, and
   // makes a CLAP plugin of any of them: an instance of the Audio Unit
   // behind the CLAP calls. A plugin's id is "au." and the unit's type,
   // subtype and manufacturer codes, as in au.aufx.Gain.Cyfi.
   //
   // The list is made the first time the factory is asked for it, and
   // kept: a unit installed later is not seen until the next load.
   ////////////////////////////////////////////////////////////////////////////
   clap_plugin_factory_t const* factory();

   ////////////////////////////////////////////////////////////////////////////
   // The plugins of one .component bundle: those of the factory's units
   // that the bundle's Info.plist lists, so a host can find, scan and keep
   // AUs by file as it does .clap files. Null where the bundle lists none
   // of them. Made once per bundle and kept.
   ////////////////////////////////////////////////////////////////////////////
   clap_plugin_factory_t const* factory(std::filesystem::path const& bundle);
}

#endif
