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
   // The least of a CLAP host: it counts what plugins ask of it.
   ////////////////////////////////////////////////////////////////////////////
   struct host_calls
   {
      int   flushes = 0;
      int   rescans = 0;
      int   resizes = 0;
      uint32_t width = 0, height = 0;
   };

   inline host_calls& calls()
   {
      static host_calls c;
      return c;
   }

   inline clap_host_t const* host()
   {
      static clap_host_params_t const params = {
         [](clap_host_t const*, clap_param_rescan_flags)
         { ++calls().rescans; }
       , [](clap_host_t const*, clap_id, clap_param_clear_flags) {}
       , [](clap_host_t const*) { ++calls().flushes; }
      };
      static clap_host_gui_t const gui = {
         [](clap_host_t const*) {}
       , [](clap_host_t const*, uint32_t w, uint32_t h)
         {
            ++calls().resizes;
            calls().width = w;
            calls().height = h;
            return true;
         }
       , [](clap_host_t const*) { return false; }
       , [](clap_host_t const*) { return false; }
       , [](clap_host_t const*, bool) {}
      };
      static clap_host_t const h = {
         CLAP_VERSION_INIT, nullptr, "clap-bridge test", "cycfi", "", "1.0"
       , [](clap_host_t const*, char const* id) -> void const*
         {
            if (!std::strcmp(id, CLAP_EXT_PARAMS))
               return &params;
            if (!std::strcmp(id, CLAP_EXT_GUI))
               return &gui;
            return nullptr;
         }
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
   union any_event
   {
      clap_event_header_t        header;
      clap_event_midi_t          midi;
      clap_event_param_value_t   param;
      clap_event_param_gesture_t gesture;
   };

   struct event_list
   {
      std::vector<any_event>     events;
      clap_input_events_t        list = {
         this
       , [](clap_input_events_t const* l) -> uint32_t
         {
            auto self = static_cast<event_list const*>(l->ctx);
            return uint32_t(self->events.size());
         }
       , [](clap_input_events_t const* l, uint32_t i)
            -> clap_event_header_t const*
         {
            auto self = static_cast<event_list const*>(l->ctx);
            return &self->events[i].header;
         }
      };

      void midi(uint32_t time, uint8_t a, uint8_t b, uint8_t c)
      {
         any_event e = {};
         e.midi.header = {sizeof(e.midi), time, CLAP_CORE_EVENT_SPACE_ID
          , CLAP_EVENT_MIDI, 0};
         e.midi.data[0] = a; e.midi.data[1] = b; e.midi.data[2] = c;
         events.push_back(e);
      }

      void param(uint32_t time, clap_id id, double value)
      {
         any_event e = {};
         e.param.header = {sizeof(e.param), time, CLAP_CORE_EVENT_SPACE_ID
          , CLAP_EVENT_PARAM_VALUE, 0};
         e.param.param_id = id;
         e.param.note_id = -1;
         e.param.port_index = -1;
         e.param.channel = -1;
         e.param.key = -1;
         e.param.value = value;
         events.push_back(e);
      }
   };

   // Events a plugin gives, kept.
   struct event_sink
   {
      std::vector<any_event>     events;
      clap_output_events_t       list = {
         this
       , [](clap_output_events_t const* l, clap_event_header_t const* h)
         {
            any_event e = {};
            std::memcpy(&e, h, std::min<std::size_t>(h->size, sizeof(e)));
            static_cast<event_sink*>(l->ctx)->events.push_back(e);
            return true;
         }
      };
   };

   ////////////////////////////////////////////////////////////////////////////
   // State in memory.
   ////////////////////////////////////////////////////////////////////////////
   struct ostream
   {
      std::vector<char>          bytes;
      clap_ostream_t             stream = {
         this
       , [](clap_ostream_t const* s, void const* buf, uint64_t n) -> int64_t
         {
            auto& b = static_cast<ostream*>(s->ctx)->bytes;
            auto p = static_cast<char const*>(buf);
            b.insert(b.end(), p, p + n);
            return int64_t(n);
         }
      };
   };

   // Reads in small pieces, as a host may.
   struct istream
   {
      std::vector<char>          bytes;
      std::size_t                pos = 0;
      clap_istream_t             stream = {
         this
       , [](clap_istream_t const* s, void* buf, uint64_t n) -> int64_t
         {
            auto& self = *static_cast<istream*>(s->ctx);
            auto const k = std::min<std::size_t>({std::size_t(n), 100
             , self.bytes.size() - self.pos});
            std::memcpy(buf, self.bytes.data() + self.pos, k);
            self.pos += k;
            return int64_t(k);
         }
      };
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

      template <typename T>
      T const* ext(char const* id) const
      {
         return static_cast<T const*>(_p->get_extension(_p, id));
      }

      bool run(event_list const* events = nullptr
       , event_sink* sink = nullptr)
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
         event_sink drop;

         clap_process_t proc = {};
         proc.steady_time = _time;
         proc.frames_count = _frames;
         proc.audio_inputs = ip.empty()? nullptr : &ib;
         proc.audio_inputs_count = ip.empty()? 0 : 1;
         proc.audio_outputs = op.empty()? nullptr : &ob;
         proc.audio_outputs_count = op.empty()? 0 : 1;
         proc.in_events = events? &events->list : &none.list;
         proc.out_events = sink? &sink->list : &drop.list;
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
