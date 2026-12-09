/*=============================================================================
   Copyright (c) 2026 Joel de Guzman

   Distributed under the MIT License [ https://opensource.org/licenses/MIT ]
=============================================================================*/
#if !defined(CLAP_BRIDGE_AU_PLUGIN_HPP_DECEMBER_10_2026)
#define CLAP_BRIDGE_AU_PLUGIN_HPP_DECEMBER_10_2026

#include <clap/clap.h>
#include <AudioToolbox/AudioToolbox.h>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace cycfi::clap_bridge::au
{
   ////////////////////////////////////////////////////////////////////////////
   // The plugin
   //
   // One Audio Unit, its main input and output buses only. Its channels
   // are chosen once, at init, from what the unit says it supports:
   // stereo, else mono, for an effect; a stereo output for an
   // instrument. Audio goes through AudioUnitRender, the input through
   // the unit's render callback; notes and MIDI go to the unit as MIDI
   // 1.0, at their sample offsets in the block.
   //
   // The unit's global parameters are the plugin's, by the same ids.
   // Changes made in the unit (its editor, a state load) reach the host as
   // output events, gestures included. The state is the unit's ClassInfo,
   // as a binary property list. The editor is the unit's Cocoa view, else
   // Apple's generic view of its parameters.
   ////////////////////////////////////////////////////////////////////////////
   class plugin
   {
   public:

                              plugin(clap_host_t const* host
                               , clap_plugin_descriptor_t const* d
                               , AudioComponent component);

      clap_plugin_t           clap;

   private:

      static plugin&          self(clap_plugin_t const* p);

      // clap_plugin_t
      static bool             init(clap_plugin_t const* p);
      static void             destroy(clap_plugin_t const* p);
      static bool             activate(clap_plugin_t const* p, double sps
                               , uint32_t min_frames, uint32_t max_frames);
      static void             deactivate(clap_plugin_t const* p);
      static bool             start_processing(clap_plugin_t const*)
                               { return true; }
      static void             stop_processing(clap_plugin_t const*) {}
      static void             reset(clap_plugin_t const* p);
      static clap_process_status process(clap_plugin_t const* p
                               , clap_process_t const* proc);
      static void const*      get_extension(clap_plugin_t const* p
                               , char const* id);
      static void             on_main_thread(clap_plugin_t const*) {}

      // Ports and latency
      static uint32_t         audio_ports_count(clap_plugin_t const* p
                               , bool is_input);
      static bool             audio_ports_get(clap_plugin_t const* p
                               , uint32_t index, bool is_input
                               , clap_audio_port_info_t* info);
      static uint32_t         latency_get(clap_plugin_t const* p);
      static uint32_t         note_ports_count(clap_plugin_t const* p
                               , bool is_input);
      static bool             note_ports_get(clap_plugin_t const* p
                               , uint32_t index, bool is_input
                               , clap_note_port_info_t* info);

      // Parameters
      static uint32_t         params_count(clap_plugin_t const* p);
      static bool             params_get_info(clap_plugin_t const* p
                               , uint32_t index, clap_param_info_t* info);
      static bool             params_get_value(clap_plugin_t const* p
                               , clap_id id, double* value);
      static bool             params_value_to_text(clap_plugin_t const* p
                               , clap_id id, double value, char* text
                               , uint32_t size);
      static bool             params_text_to_value(clap_plugin_t const* p
                               , clap_id id, char const* text
                               , double* value);
      static void             params_flush(clap_plugin_t const* p
                               , clap_input_events_t const* in
                               , clap_output_events_t const* out);

      // State
      static bool             state_save(clap_plugin_t const* p
                               , clap_ostream_t const* stream);
      static bool             state_load(clap_plugin_t const* p
                               , clap_istream_t const* stream);

      // Editor, in au_gui.mm
      static bool             gui_is_api_supported(clap_plugin_t const* p
                               , char const* api, bool floating);
      static bool             gui_get_preferred_api(clap_plugin_t const* p
                               , char const** api, bool* floating);
      static bool             gui_create(clap_plugin_t const* p
                               , char const* api, bool floating);
      static void             gui_destroy(clap_plugin_t const* p);
      static bool             gui_set_scale(clap_plugin_t const* p
                               , double scale);
      static bool             gui_get_size(clap_plugin_t const* p
                               , uint32_t* width, uint32_t* height);
      static bool             gui_can_resize(clap_plugin_t const* p);
      static bool             gui_get_resize_hints(clap_plugin_t const* p
                               , clap_gui_resize_hints_t* hints);
      static bool             gui_adjust_size(clap_plugin_t const* p
                               , uint32_t* width, uint32_t* height);
      static bool             gui_set_size(clap_plugin_t const* p
                               , uint32_t width, uint32_t height);
      static bool             gui_set_parent(clap_plugin_t const* p
                               , clap_window_t const* window);
      static bool             gui_set_transient(clap_plugin_t const* p
                               , clap_window_t const* window);
      static void             gui_suggest_title(clap_plugin_t const* p
                               , char const* title);
      static bool             gui_show(clap_plugin_t const* p);
      static bool             gui_hide(clap_plugin_t const* p);

      static OSStatus         render_input(void* ref
                               , AudioUnitRenderActionFlags* flags
                               , AudioTimeStamp const* time, UInt32 bus
                               , UInt32 frames, AudioBufferList* data);
      static void             on_unit_event(void* ref, void* object
                               , AudioUnitEvent const* event
                               , UInt64 host_time
                               , AudioUnitParameterValue value);

      void                    choose_channels();
      bool                    set_format(AudioUnitScope scope
                               , uint32_t channels, double sps);
      void                    scan_parameters();
      void                    listen();
      int                     index_of(clap_id id) const;
      void                    apply_events(clap_input_events_t const* in
                               , bool scheduled);
      void                    push_changes(clap_output_events_t const* out);

      // A parameter, as the unit describes it.
      struct parameter
      {
         AudioUnitParameterID       id;
         std::string                name;
         std::string                unit_name;
         std::vector<std::string>   value_names;   // indexed parameters
         AudioUnitParameterInfo     info;
      };

      // Changes made in the unit, waiting to go to the host.
      struct change
      {
         enum : uint8_t { value = 1, begin = 2, end = 4 };
         std::atomic<float>         to{0};
         std::atomic<uint8_t>       what{0};
      };

      clap_host_t const*      _host;
      clap_host_params_t const* _host_params = nullptr;
      clap_host_gui_t const*  _host_gui = nullptr;
      AudioComponent          _component;
      AudioUnit               _unit = nullptr;
      bool                    _takes_notes = false;
      uint32_t                _ins = 2;
      uint32_t                _outs = 2;
      uint32_t                _latency = 0;

      std::vector<parameter>  _params;
      std::unique_ptr<change[]> _changes;
      AUEventListenerRef      _listener = nullptr;

      // The editor: an NSView and the observer of its size, retained.
      void*                   _view = nullptr;
      void*                   _view_observer = nullptr;
      bool                    _sizing = false;

      // Audio thread
      Float64                 _sample_time = 0;
      clap_audio_buffer_t const* _input = nullptr;
      std::vector<char>       _list;      // an AudioBufferList, _outs wide
      std::vector<std::vector<float>> _spare;
   };

   // A CLAP plugin around an instance of the Audio Unit, made by init.
   clap_plugin_t const* make_plugin(clap_host_t const* host
    , clap_plugin_descriptor_t const* descriptor, AudioComponent component);
}

#endif
