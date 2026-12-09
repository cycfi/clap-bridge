/*=============================================================================
   Copyright (c) 2026 Joel de Guzman

   Distributed under the MIT License [ https://opensource.org/licenses/MIT ]
=============================================================================*/
#if !defined(CLAP_BRIDGE_AU_PLUGIN_HPP_DECEMBER_10_2026)
#define CLAP_BRIDGE_AU_PLUGIN_HPP_DECEMBER_10_2026

#include <clap/clap.h>
#include <AudioToolbox/AudioToolbox.h>

namespace cycfi::clap_bridge::au
{
   // A CLAP plugin around an instance of the Audio Unit, made by init.
   clap_plugin_t const* make_plugin(clap_host_t const* host
    , clap_plugin_descriptor_t const* descriptor, AudioComponent component);
}

#endif
