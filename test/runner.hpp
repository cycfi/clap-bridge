/*=============================================================================
   Copyright (c) 2026 Joel de Guzman

   Distributed under the MIT License [ https://opensource.org/licenses/MIT ]
=============================================================================*/
#if !defined(CLAP_BRIDGE_TEST_RUNNER_HPP_DECEMBER_10_2026)
#define CLAP_BRIDGE_TEST_RUNNER_HPP_DECEMBER_10_2026

#include <clap/clap.h>
#include <dlfcn.h>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace cycfi::clap_bridge::test
{
   ////////////////////////////////////////////////////////////////////////////
   // The least of a CLAP host: no extensions, requests ignored.
   ////////////////////////////////////////////////////////////////////////////
   inline clap_host_t const* host()
   {
      static clap_host_t const h = {
         CLAP_VERSION_INIT, nullptr, "clap-bridge test", "cycfi", "", "1.0"
       , [](clap_host_t const*, char const*) -> void const* { return nullptr; }
       , [](clap_host_t const*) {}
       , [](clap_host_t const*) {}
       , [](clap_host_t const*) {}
      };
      return &h;
   }

   ////////////////////////////////////////////////////////////////////////////
   // A .clap's factory, by path; the binary stays loaded.
   ////////////////////////////////////////////////////////////////////////////
   inline clap_plugin_factory_t const* load(std::filesystem::path const& clap)
   {
      auto bin = clap / "Contents" / "MacOS" / clap.stem();
      auto h = dlopen(bin.c_str(), RTLD_NOW | RTLD_LOCAL);
      if (!h)
         return nullptr;
      auto e = static_cast<clap_plugin_entry_t const*>(dlsym(h, "clap_entry"));
      if (!e || !e->init(clap.c_str()))
         return nullptr;
      return static_cast<clap_plugin_factory_t const*>(
         e->get_factory(CLAP_PLUGIN_FACTORY_ID));
   }

   // The id of the factory's plugin with this name, or empty.
   inline std::string find(clap_plugin_factory_t const* f, char const* name)
   {
      for (uint32_t i = 0, n = f->get_plugin_count(f); i != n; ++i)
      {
         auto d = f->get_plugin_descriptor(f, i);
         if (!std::strcmp(d->name, name))
            return d->id;
      }
      return {};
   }

   ////////////////////////////////////////////////////////////////////////////
   // Events in a block, in time order.
   ////////////////////////////////////////////////////////////////////////////
   struct event_list
   {
      std::vector<clap_event_midi_t> midi;
      clap_input_events_t           list = {
         this
       , [](clap_input_events_t const* l) -> uint32_t
         {
            auto self = static_cast<event_list const*>(l->ctx);
            return uint32_t(self->midi.size());
         }
       , [](clap_input_events_t const* l, uint32_t i)
            -> clap_event_header_t const*
         {
            return &static_cast<event_list const*>(l->ctx)->midi[i].header;
         }
      };

      void add(uint32_t time, uint8_t a, uint8_t b, uint8_t c)
      {
         clap_event_midi_t e = {};
         e.header = {sizeof(e), time, CLAP_CORE_EVENT_SPACE_ID
          , CLAP_EVENT_MIDI, 0};
         e.port_index = 0;
         e.data[0] = a; e.data[1] = b; e.data[2] = c;
         midi.push_back(e);
      }
   };

   ////////////////////////////////////////////////////////////////////////////
   // A plugin, made, activated and run a block at a time.
   ////////////////////////////////////////////////////////////////////////////
   class runner
   {
   public:

      runner(clap_plugin_factory_t const* f, std::string const& id
       , double sps, uint32_t frames)
       : _frames(frames)
      {
         _p = f->create_plugin(f, host(), id.c_str());
         if (!_p || !_p->init(_p))
            return;
         auto ports = static_cast<clap_plugin_audio_ports_t const*>(
            _p->get_extension(_p, CLAP_EXT_AUDIO_PORTS));
         auto channels = [&](bool in)
         {
            clap_audio_port_info_t info;
            if (ports && ports->count(_p, in) > 0
               && ports->get(_p, 0, in, &info))
               return info.channel_count;
            return uint32_t(0);
         };
         _in.assign(channels(true), std::vector<float>(frames, 0.0f));
         _out.assign(channels(false), std::vector<float>(frames, 0.0f));
         _ok = _p->activate(_p, sps, 1, frames) && _p->start_processing(_p);
      }

      ~runner()
      {
         if (_p)
         {
            if (_ok)
            {
               _p->stop_processing(_p);
               _p->deactivate(_p);
            }
            _p->destroy(_p);
         }
      }

      bool ok() const { return _ok; }
      clap_plugin_t const* plugin() const { return _p; }
      std::vector<std::vector<float>>& in() { return _in; }
      std::vector<std::vector<float>> const& out() const { return _out; }

      bool run(event_list const* events = nullptr)
      {
         std::vector<float*> ip, op;
         for (auto& c : _in)
            ip.push_back(c.data());
         for (auto& c : _out)
            op.push_back(c.data());
         clap_audio_buffer_t ib = {ip.data(), nullptr
          , uint32_t(ip.size()), 0, 0};
         clap_audio_buffer_t ob = {op.data(), nullptr
          , uint32_t(op.size()), 0, 0};

         static event_list const none;
         static clap_output_events_t const out_events = {
            nullptr
          , [](clap_output_events_t const*, clap_event_header_t const*)
            { return true; }
         };

         clap_process_t proc = {};
         proc.steady_time = _time;
         proc.frames_count = _frames;
         proc.audio_inputs = ip.empty()? nullptr : &ib;
         proc.audio_inputs_count = ip.empty()? 0 : 1;
         proc.audio_outputs = op.empty()? nullptr : &ob;
         proc.audio_outputs_count = op.empty()? 0 : 1;
         proc.in_events = events? &events->list : &none.list;
         proc.out_events = &out_events;
         _time += _frames;
         return _p->process(_p, &proc) != CLAP_PROCESS_ERROR;
      }

   private:

      clap_plugin_t const*          _p = nullptr;
      uint32_t                      _frames;
      int64_t                       _time = 0;
      bool                          _ok = false;
      std::vector<std::vector<float>> _in, _out;
   };
}

#endif
