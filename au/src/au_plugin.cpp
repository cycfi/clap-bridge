/*=============================================================================
   Copyright (c) 2026 Joel de Guzman

   Distributed under the MIT License [ https://opensource.org/licenses/MIT ]
=============================================================================*/
#include "au_plugin.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace cycfi::clap_bridge::au
{
   namespace
   {
      ////////////////////////////////////////////////////////////////////////
      // The plugin
      //
      // One Audio Unit, its main input and output buses only. Its channels
      // are chosen once, at init, from what the unit says it supports:
      // stereo, else mono, for an effect; a stereo output for an
      // instrument. Audio goes through AudioUnitRender, the input through
      // the unit's render callback; notes and MIDI go to the unit as MIDI
      // 1.0, at their sample offsets in the block.
      ////////////////////////////////////////////////////////////////////////
      class plugin
      {
      public:

                              plugin(clap_host_t const* host
                               , clap_plugin_descriptor_t const* d
                               , AudioComponent component);

         clap_plugin_t        clap;

      private:

         static plugin&       self(clap_plugin_t const* p);

         // clap_plugin_t
         static bool          init(clap_plugin_t const* p);
         static void          destroy(clap_plugin_t const* p);
         static bool          activate(clap_plugin_t const* p, double sps
                               , uint32_t min_frames, uint32_t max_frames);
         static void          deactivate(clap_plugin_t const* p);
         static bool          start_processing(clap_plugin_t const*)
                               { return true; }
         static void          stop_processing(clap_plugin_t const*) {}
         static void          reset(clap_plugin_t const* p);
         static clap_process_status process(clap_plugin_t const* p
                               , clap_process_t const* proc);
         static void const*   get_extension(clap_plugin_t const* p
                               , char const* id);
         static void          on_main_thread(clap_plugin_t const*) {}

         // Extensions
         static uint32_t      audio_ports_count(clap_plugin_t const* p
                               , bool is_input);
         static bool          audio_ports_get(clap_plugin_t const* p
                               , uint32_t index, bool is_input
                               , clap_audio_port_info_t* info);
         static uint32_t      latency_get(clap_plugin_t const* p);
         static uint32_t      note_ports_count(clap_plugin_t const* p
                               , bool is_input);
         static bool          note_ports_get(clap_plugin_t const* p
                               , uint32_t index, bool is_input
                               , clap_note_port_info_t* info);

         static OSStatus      render_input(void* ref
                               , AudioUnitRenderActionFlags* flags
                               , AudioTimeStamp const* time, UInt32 bus
                               , UInt32 frames, AudioBufferList* data);

         void                 choose_channels();
         bool                 set_format(AudioUnitScope scope
                               , uint32_t channels, double sps);
         void                 send_events(clap_input_events_t const* in);

         clap_host_t const*   _host;
         AudioComponent       _component;
         AudioUnit            _unit = nullptr;
         bool                 _takes_notes = false;
         uint32_t             _ins = 2;
         uint32_t             _outs = 2;
         uint32_t             _latency = 0;

         // Audio thread
         Float64              _sample_time = 0;
         clap_audio_buffer_t const* _input = nullptr;
         std::vector<char>    _list;      // an AudioBufferList, _outs wide
         std::vector<std::vector<float>> _spare;
      };

      plugin::plugin(clap_host_t const* host
       , clap_plugin_descriptor_t const* d, AudioComponent component)
       : clap{
            d, this, init, destroy, activate, deactivate
          , start_processing, stop_processing, reset, process
          , get_extension, on_main_thread
         }
       , _host(host)
       , _component(component)
      {}

      plugin& plugin::self(clap_plugin_t const* p)
      {
         return *static_cast<plugin*>(p->plugin_data);
      }

      bool plugin::init(clap_plugin_t const* p)
      {
         auto& s = self(p);
         if (AudioComponentInstanceNew(s._component, &s._unit) != noErr)
            return false;

         AudioComponentDescription d;
         AudioComponentGetDescription(s._component, &d);
         s._takes_notes = d.componentType == kAudioUnitType_MusicDevice
            || d.componentType == kAudioUnitType_MusicEffect;
         if (d.componentType == kAudioUnitType_MusicDevice)
            s._ins = 0;
         s.choose_channels();
         return true;
      }

      // A negative count in AUChannelInfo is a wildcard: -1 is "as many
      // as the other side", -2 and below "any number".
      void plugin::choose_channels()
      {
         UInt32 size = 0;
         Boolean writable = false;
         if (AudioUnitGetPropertyInfo(_unit
            , kAudioUnitProperty_SupportedNumChannels
            , kAudioUnitScope_Global, 0, &size, &writable) != noErr
            || size == 0)
            return;

         std::vector<AUChannelInfo> v(size / sizeof(AUChannelInfo));
         if (AudioUnitGetProperty(_unit
            , kAudioUnitProperty_SupportedNumChannels
            , kAudioUnitScope_Global, 0, v.data(), &size) != noErr)
            return;

         auto fits = [](SInt16 has, uint32_t want)
         {
            return has < 0 || uint32_t(has) == want;
         };
         auto pick = [&](uint32_t in, uint32_t out)
         {
            for (auto const& c : v)
            {
               if (fits(c.inChannels, in) && fits(c.outChannels, out))
               {
                  _ins = in;
                  _outs = out;
                  return true;
               }
            }
            return false;
         };

         if (_ins == 0)
         {
            if (!pick(0, 2) && !pick(0, 1) && v[0].outChannels > 0)
               _outs = uint32_t(v[0].outChannels);
         }
         else if (!pick(2, 2) && !pick(1, 1) && !pick(1, 2))
         {
            _ins = v[0].inChannels > 0? uint32_t(v[0].inChannels) : 2;
            _outs = v[0].outChannels > 0? uint32_t(v[0].outChannels) : 2;
         }
      }

      void plugin::destroy(clap_plugin_t const* p)
      {
         auto* s = &self(p);
         if (s->_unit)
            AudioComponentInstanceDispose(s->_unit);
         delete s;
      }

      // 32-bit float, one buffer per channel.
      bool plugin::set_format(AudioUnitScope scope, uint32_t channels
       , double sps)
      {
         AudioStreamBasicDescription f = {};
         f.mSampleRate = sps;
         f.mFormatID = kAudioFormatLinearPCM;
         f.mFormatFlags = AudioFormatFlags(kAudioFormatFlagsNativeFloatPacked)
            | AudioFormatFlags(kAudioFormatFlagIsNonInterleaved);
         f.mBytesPerPacket = sizeof(float);
         f.mFramesPerPacket = 1;
         f.mBytesPerFrame = sizeof(float);
         f.mChannelsPerFrame = channels;
         f.mBitsPerChannel = 32;
         return AudioUnitSetProperty(_unit, kAudioUnitProperty_StreamFormat
          , scope, 0, &f, sizeof(f)) == noErr;
      }

      bool plugin::activate(clap_plugin_t const* p, double sps
       , uint32_t, uint32_t max_frames)
      {
         auto& s = self(p);
         if (!s.set_format(kAudioUnitScope_Output, s._outs, sps))
            return false;
         if (s._ins > 0)
         {
            if (!s.set_format(kAudioUnitScope_Input, s._ins, sps))
               return false;
            AURenderCallbackStruct cb = {render_input, &s};
            AudioUnitSetProperty(s._unit
             , kAudioUnitProperty_SetRenderCallback
             , kAudioUnitScope_Input, 0, &cb, sizeof(cb));
         }
         UInt32 frames = max_frames;
         AudioUnitSetProperty(s._unit
          , kAudioUnitProperty_MaximumFramesPerSlice
          , kAudioUnitScope_Global, 0, &frames, sizeof(frames));

         if (AudioUnitInitialize(s._unit) != noErr)
            return false;

         Float64 seconds = 0;
         UInt32 size = sizeof(seconds);
         if (AudioUnitGetProperty(s._unit, kAudioUnitProperty_Latency
            , kAudioUnitScope_Global, 0, &seconds, &size) == noErr)
            s._latency = uint32_t(std::lround(seconds * sps));

         s._list.assign(offsetof(AudioBufferList, mBuffers)
            + sizeof(AudioBuffer) * s._outs, 0);
         s._spare.assign(s._outs, std::vector<float>(max_frames, 0.0f));
         s._sample_time = 0;
         return true;
      }

      void plugin::deactivate(clap_plugin_t const* p)
      {
         AudioUnitUninitialize(self(p)._unit);
      }

      void plugin::reset(clap_plugin_t const* p)
      {
         AudioUnitReset(self(p)._unit, kAudioUnitScope_Global, 0);
      }

      // The unit asks for its input: the block's, channel by channel;
      // channels the host did not give are silent.
      OSStatus plugin::render_input(void* ref
       , AudioUnitRenderActionFlags*, AudioTimeStamp const*, UInt32
       , UInt32 frames, AudioBufferList* data)
      {
         auto& s = *static_cast<plugin*>(ref);
         auto const in = s._input;
         for (UInt32 ch = 0; ch != data->mNumberBuffers; ++ch)
         {
            auto dst = static_cast<float*>(data->mBuffers[ch].mData);
            if (!dst)
               continue;
            if (in && ch < in->channel_count && in->data32)
               std::memcpy(dst, in->data32[ch], frames * sizeof(float));
            else
               std::memset(dst, 0, frames * sizeof(float));
         }
         return noErr;
      }

      // Notes and MIDI 1.0 messages, as MIDI 1.0 to the unit.
      void plugin::send_events(clap_input_events_t const* in)
      {
         if (!in || !_takes_notes)
            return;
         for (uint32_t i = 0, n = in->size(in); i != n; ++i)
         {
            auto h = in->get(in, i);
            if (h->space_id != CLAP_CORE_EVENT_SPACE_ID)
               continue;
            switch (h->type)
            {
               case CLAP_EVENT_NOTE_ON:
               case CLAP_EVENT_NOTE_OFF:
               {
                  auto e = reinterpret_cast<clap_event_note_t const*>(h);
                  auto const on = h->type == CLAP_EVENT_NOTE_ON;
                  auto vel = UInt32(std::lround(e->velocity * 127));
                  if (on)
                     vel = std::clamp<UInt32>(vel, 1, 127);
                  auto const ch = UInt32(std::max<int16_t>(e->channel, 0));
                  MusicDeviceMIDIEvent(_unit, (on? 0x90 : 0x80) | (ch & 0xF)
                   , UInt32(e->key), std::min<UInt32>(vel, 127), h->time);
                  break;
               }
               case CLAP_EVENT_MIDI:
               {
                  auto e = reinterpret_cast<clap_event_midi_t const*>(h);
                  MusicDeviceMIDIEvent(_unit, e->data[0], e->data[1]
                   , e->data[2], h->time);
                  break;
               }
               default:
                  break;
            }
         }
      }

      clap_process_status plugin::process(clap_plugin_t const* p
       , clap_process_t const* proc)
      {
         auto& s = self(p);
         auto const frames = proc->frames_count;
         s.send_events(proc->in_events);

         s._input = proc->audio_inputs_count > 0?
            &proc->audio_inputs[0] : nullptr;
         auto out = proc->audio_outputs_count > 0?
            &proc->audio_outputs[0] : nullptr;

         // The unit renders into the host's buffers where there are any.
         auto list = reinterpret_cast<AudioBufferList*>(s._list.data());
         list->mNumberBuffers = s._outs;
         for (uint32_t ch = 0; ch != s._outs; ++ch)
         {
            auto& b = list->mBuffers[ch];
            b.mNumberChannels = 1;
            b.mDataByteSize = UInt32(frames * sizeof(float));
            b.mData = (out && ch < out->channel_count)?
               out->data32[ch] : s._spare[ch].data();
         }

         AudioTimeStamp time = {};
         time.mSampleTime = s._sample_time;
         time.mFlags = kAudioTimeStampSampleTimeValid;
         AudioUnitRenderActionFlags flags = 0;
         auto const err = AudioUnitRender(s._unit, &flags, &time, 0
          , frames, list);
         s._sample_time += frames;
         s._input = nullptr;
         if (err != noErr)
            return CLAP_PROCESS_ERROR;

         // A unit may answer with buffers of its own.
         for (uint32_t ch = 0; out && ch < s._outs && ch < out->channel_count
            ; ++ch)
         {
            auto src = list->mBuffers[ch].mData;
            if (src && src != out->data32[ch])
               std::memcpy(out->data32[ch], src, frames * sizeof(float));
         }
         return CLAP_PROCESS_CONTINUE;
      }

      uint32_t plugin::audio_ports_count(clap_plugin_t const* p
       , bool is_input)
      {
         auto& s = self(p);
         return (is_input? s._ins : s._outs) > 0? 1 : 0;
      }

      bool plugin::audio_ports_get(clap_plugin_t const* p, uint32_t index
       , bool is_input, clap_audio_port_info_t* info)
      {
         auto& s = self(p);
         auto const n = is_input? s._ins : s._outs;
         if (index != 0 || n == 0)
            return false;
         info->id = 0;
         std::strncpy(info->name, is_input? "Input" : "Output"
          , sizeof(info->name));
         info->flags = CLAP_AUDIO_PORT_IS_MAIN;
         info->channel_count = n;
         info->port_type = n == 2? CLAP_PORT_STEREO
            : n == 1? CLAP_PORT_MONO : nullptr;
         info->in_place_pair = CLAP_INVALID_ID;
         return true;
      }

      uint32_t plugin::latency_get(clap_plugin_t const* p)
      {
         return self(p)._latency;
      }

      uint32_t plugin::note_ports_count(clap_plugin_t const* p
       , bool is_input)
      {
         return is_input && self(p)._takes_notes? 1 : 0;
      }

      bool plugin::note_ports_get(clap_plugin_t const* p, uint32_t index
       , bool is_input, clap_note_port_info_t* info)
      {
         if (index != 0 || !is_input || !self(p)._takes_notes)
            return false;
         info->id = 0;
         info->supported_dialects =
            CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
         info->preferred_dialect = CLAP_NOTE_DIALECT_MIDI;
         std::strncpy(info->name, "Notes", sizeof(info->name));
         return true;
      }

      void const* plugin::get_extension(clap_plugin_t const*, char const* id)
      {
         static clap_plugin_audio_ports_t const audio_ports =
            {audio_ports_count, audio_ports_get};
         static clap_plugin_latency_t const latency = {latency_get};
         static clap_plugin_note_ports_t const note_ports =
            {note_ports_count, note_ports_get};

         if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS))
            return &audio_ports;
         if (!std::strcmp(id, CLAP_EXT_LATENCY))
            return &latency;
         if (!std::strcmp(id, CLAP_EXT_NOTE_PORTS))
            return &note_ports;
         return nullptr;
      }
   }

   clap_plugin_t const* make_plugin(clap_host_t const* host
    , clap_plugin_descriptor_t const* descriptor, AudioComponent component)
   {
      return &(new plugin(host, descriptor, component))->clap;
   }
}
