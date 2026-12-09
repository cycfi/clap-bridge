/*=============================================================================
   Copyright (c) 2026 Joel de Guzman

   Distributed under the MIT License [ https://opensource.org/licenses/MIT ]
=============================================================================*/
#include "au_plugin.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace cycfi::clap_bridge::au
{
   namespace
   {
      std::string to_string(CFStringRef s)
      {
         if (!s)
            return {};
         char buf[512];
         if (CFStringGetCString(s, buf, sizeof(buf), kCFStringEncodingUTF8))
            return buf;
         return {};
      }

      // The unit's name for its parameter's unit of measure.
      char const* unit_name(AudioUnitParameterUnit unit)
      {
         switch (unit)
         {
            case kAudioUnitParameterUnit_Percent:              return "%";
            case kAudioUnitParameterUnit_Seconds:              return "s";
            case kAudioUnitParameterUnit_SampleFrames:         return "samples";
            case kAudioUnitParameterUnit_Phase:                return "deg";
            case kAudioUnitParameterUnit_Hertz:                return "Hz";
            case kAudioUnitParameterUnit_Cents:                return "cents";
            case kAudioUnitParameterUnit_RelativeSemiTones:
               return "semitones";
            case kAudioUnitParameterUnit_Decibels:             return "dB";
            case kAudioUnitParameterUnit_Degrees:              return "deg";
            case kAudioUnitParameterUnit_Milliseconds:         return "ms";
            case kAudioUnitParameterUnit_BPM:                  return "BPM";
            case kAudioUnitParameterUnit_Beats:                return "beats";
            case kAudioUnitParameterUnit_Octaves:              return "octaves";
            default:                                           return "";
         }
      }

      bool is_stepped(AudioUnitParameterInfo const& info)
      {
         return info.unit == kAudioUnitParameterUnit_Indexed
            || info.unit == kAudioUnitParameterUnit_Boolean
            || info.unit == kAudioUnitParameterUnit_MIDINoteNumber
            || info.unit == kAudioUnitParameterUnit_MIDIController;
      }
   }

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

      s._host_params = static_cast<clap_host_params_t const*>(
         s._host->get_extension(s._host, CLAP_EXT_PARAMS));
      s._host_gui = static_cast<clap_host_gui_t const*>(
         s._host->get_extension(s._host, CLAP_EXT_GUI));

      AudioComponentDescription d;
      AudioComponentGetDescription(s._component, &d);
      s._takes_notes = d.componentType == kAudioUnitType_MusicDevice
         || d.componentType == kAudioUnitType_MusicEffect;
      if (d.componentType == kAudioUnitType_MusicDevice)
         s._ins = 0;
      s.choose_channels();
      s.scan_parameters();
      s.listen();
      return true;
   }

   // A negative count in AUChannelInfo is a wildcard: -1 is "as many as
   // the other side", -2 and below "any number".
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
      gui_destroy(p);
      if (s->_listener)
         AUListenerDispose(s->_listener);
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
         AudioUnitSetProperty(s._unit, kAudioUnitProperty_SetRenderCallback
          , kAudioUnitScope_Input, 0, &cb, sizeof(cb));
      }
      UInt32 frames = max_frames;
      AudioUnitSetProperty(s._unit, kAudioUnitProperty_MaximumFramesPerSlice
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

   // Parameter values, notes and MIDI 1.0 messages, to the unit. In a
   // block, parameters are scheduled at their offsets; outside one, set.
   void plugin::apply_events(clap_input_events_t const* in, bool scheduled)
   {
      if (!in)
         return;
      for (uint32_t i = 0, n = in->size(in); i != n; ++i)
      {
         auto h = in->get(in, i);
         if (h->space_id != CLAP_CORE_EVENT_SPACE_ID)
            continue;
         switch (h->type)
         {
            case CLAP_EVENT_PARAM_VALUE:
            {
               auto e = reinterpret_cast<clap_event_param_value_t const*>(h);
               auto const v = AudioUnitParameterValue(e->value);
               if (scheduled)
               {
                  AudioUnitParameterEvent pe = {};
                  pe.scope = kAudioUnitScope_Global;
                  pe.element = 0;
                  pe.parameter = e->param_id;
                  pe.eventType = kParameterEvent_Immediate;
                  pe.eventValues.immediate.bufferOffset = h->time;
                  pe.eventValues.immediate.value = v;
                  AudioUnitScheduleParameters(_unit, &pe, 1);
               }
               else
               {
                  AudioUnitSetParameter(_unit, e->param_id
                   , kAudioUnitScope_Global, 0, v, 0);
               }
               break;
            }
            case CLAP_EVENT_NOTE_ON:
            case CLAP_EVENT_NOTE_OFF:
            {
               if (!_takes_notes)
                  break;
               auto e = reinterpret_cast<clap_event_note_t const*>(h);
               auto const on = h->type == CLAP_EVENT_NOTE_ON;
               auto vel = UInt32(std::lround(e->velocity * 127));
               vel = on? std::clamp<UInt32>(vel, 1, 127)
                  : std::min<UInt32>(vel, 127);
               auto const ch = UInt32(std::max<int16_t>(e->channel, 0));
               MusicDeviceMIDIEvent(_unit, (on? 0x90 : 0x80) | (ch & 0xF)
                , UInt32(e->key), vel, h->time);
               break;
            }
            case CLAP_EVENT_MIDI:
            {
               if (!_takes_notes)
                  break;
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
      s.apply_events(proc->in_events, true);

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
      s.push_changes(proc->out_events);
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

   ////////////////////////////////////////////////////////////////////////////
   // Ports and latency
   ////////////////////////////////////////////////////////////////////////////
   uint32_t plugin::audio_ports_count(clap_plugin_t const* p, bool is_input)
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
      std::snprintf(info->name, sizeof(info->name), "%s"
       , is_input? "Input" : "Output");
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

   uint32_t plugin::note_ports_count(clap_plugin_t const* p, bool is_input)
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
      std::snprintf(info->name, sizeof(info->name), "Notes");
      return true;
   }

   ////////////////////////////////////////////////////////////////////////////
   // Parameters
   ////////////////////////////////////////////////////////////////////////////
   void plugin::scan_parameters()
   {
      UInt32 size = 0;
      Boolean writable = false;
      if (AudioUnitGetPropertyInfo(_unit, kAudioUnitProperty_ParameterList
         , kAudioUnitScope_Global, 0, &size, &writable) != noErr
         || size == 0)
         return;

      std::vector<AudioUnitParameterID> ids(
         size / sizeof(AudioUnitParameterID));
      if (AudioUnitGetProperty(_unit, kAudioUnitProperty_ParameterList
         , kAudioUnitScope_Global, 0, ids.data(), &size) != noErr)
         return;

      for (auto id : ids)
      {
         parameter p{id, {}, {}, {}, {}};
         UInt32 isize = sizeof(p.info);
         if (AudioUnitGetProperty(_unit, kAudioUnitProperty_ParameterInfo
            , kAudioUnitScope_Global, id, &p.info, &isize) != noErr)
            continue;

         auto const flags = p.info.flags;
         p.name = (flags & kAudioUnitParameterFlag_HasCFNameString)?
            to_string(p.info.cfNameString) : std::string(p.info.name);
         p.unit_name = p.info.unit == kAudioUnitParameterUnit_CustomUnit?
            to_string(p.info.unitName) : unit_name(p.info.unit);

         // Strings the unit gives us to release, as CAAUParameter does.
         if (flags & kAudioUnitParameterFlag_CFNameRelease)
         {
            if ((flags & kAudioUnitParameterFlag_HasCFNameString)
               && p.info.cfNameString)
               CFRelease(p.info.cfNameString);
            if (p.info.unit == kAudioUnitParameterUnit_CustomUnit
               && p.info.unitName)
               CFRelease(p.info.unitName);
         }
         p.info.cfNameString = nullptr;
         p.info.unitName = nullptr;

         if (p.info.unit == kAudioUnitParameterUnit_Indexed)
         {
            CFArrayRef names = nullptr;
            UInt32 nsize = sizeof(names);
            if (AudioUnitGetProperty(_unit
               , kAudioUnitProperty_ParameterValueStrings
               , kAudioUnitScope_Global, id, &names, &nsize) == noErr
               && names)
            {
               for (CFIndex i = 0, n = CFArrayGetCount(names); i != n; ++i)
               {
                  p.value_names.push_back(to_string(static_cast<CFStringRef>(
                     CFArrayGetValueAtIndex(names, i))));
               }
               CFRelease(names);
            }
         }
         _params.push_back(std::move(p));
      }
      _changes = std::make_unique<change[]>(_params.size());
   }

   int plugin::index_of(clap_id id) const
   {
      for (std::size_t i = 0; i != _params.size(); ++i)
      {
         if (_params[i].id == id)
            return int(i);
      }
      return -1;
   }

   // Changes made in the unit arrive here on the main run loop.
   void plugin::listen()
   {
      if (_params.empty())
         return;
      if (AUEventListenerCreate(on_unit_event, this, CFRunLoopGetMain()
         , kCFRunLoopCommonModes, 0.005, 0.005, &_listener) != noErr)
      {
         _listener = nullptr;
         return;
      }
      AudioUnitEventType const types[] = {
         kAudioUnitEvent_ParameterValueChange
       , kAudioUnitEvent_BeginParameterChangeGesture
       , kAudioUnitEvent_EndParameterChangeGesture
      };
      for (auto const& p : _params)
      {
         for (auto type : types)
         {
            AudioUnitEvent e = {};
            e.mEventType = type;
            e.mArgument.mParameter = {
               _unit, p.id, kAudioUnitScope_Global, 0
            };
            AUEventListenerAddEventType(_listener, this, &e);
         }
      }
   }

   void plugin::on_unit_event(void* ref, void*, AudioUnitEvent const* event
    , UInt64, AudioUnitParameterValue value)
   {
      auto& s = *static_cast<plugin*>(ref);
      auto const i = s.index_of(event->mArgument.mParameter.mParameterID);
      if (i < 0)
         return;
      auto& c = s._changes[i];
      switch (event->mEventType)
      {
         case kAudioUnitEvent_ParameterValueChange:
            c.to.store(value, std::memory_order_relaxed);
            c.what.fetch_or(change::value, std::memory_order_release);
            break;
         case kAudioUnitEvent_BeginParameterChangeGesture:
            c.what.fetch_or(change::begin, std::memory_order_release);
            break;
         case kAudioUnitEvent_EndParameterChangeGesture:
            c.what.fetch_or(change::end, std::memory_order_release);
            break;
         default:
            return;
      }
      if (s._host_params)
         s._host_params->request_flush(s._host);
   }

   // The unit's own changes, as output events: a gesture's start, the
   // value, then its end.
   void plugin::push_changes(clap_output_events_t const* out)
   {
      if (!out || !_changes)
         return;
      for (std::size_t i = 0; i != _params.size(); ++i)
      {
         auto& c = _changes[i];
         if (c.what.load(std::memory_order_relaxed) == 0)
            continue;
         auto const what = c.what.exchange(0, std::memory_order_acquire);
         auto const id = _params[i].id;

         auto gesture = [&](uint16_t type)
         {
            clap_event_param_gesture_t e = {};
            e.header = {sizeof(e), 0, CLAP_CORE_EVENT_SPACE_ID, type, 0};
            e.param_id = id;
            out->try_push(out, &e.header);
         };
         if (what & change::begin)
            gesture(CLAP_EVENT_PARAM_GESTURE_BEGIN);
         if (what & change::value)
         {
            clap_event_param_value_t e = {};
            e.header = {sizeof(e), 0, CLAP_CORE_EVENT_SPACE_ID
             , CLAP_EVENT_PARAM_VALUE, 0};
            e.param_id = id;
            e.note_id = -1;
            e.port_index = -1;
            e.channel = -1;
            e.key = -1;
            e.value = c.to.load(std::memory_order_relaxed);
            out->try_push(out, &e.header);
         }
         if (what & change::end)
            gesture(CLAP_EVENT_PARAM_GESTURE_END);
      }
   }

   uint32_t plugin::params_count(clap_plugin_t const* p)
   {
      return uint32_t(self(p)._params.size());
   }

   bool plugin::params_get_info(clap_plugin_t const* p, uint32_t index
    , clap_param_info_t* info)
   {
      auto& s = self(p);
      if (index >= s._params.size())
         return false;
      auto const& prm = s._params[index];
      *info = {};
      info->id = prm.id;
      info->flags = 0;
      if (prm.info.flags & kAudioUnitParameterFlag_IsWritable)
         info->flags |= CLAP_PARAM_IS_AUTOMATABLE;
      else
         info->flags |= CLAP_PARAM_IS_READONLY;
      if (is_stepped(prm.info))
         info->flags |= CLAP_PARAM_IS_STEPPED;
      if (!prm.value_names.empty())
         info->flags |= CLAP_PARAM_IS_ENUM;
      std::snprintf(info->name, sizeof(info->name), "%s", prm.name.c_str());
      info->min_value = prm.info.minValue;
      info->max_value = prm.info.maxValue;
      info->default_value = prm.info.defaultValue;
      return true;
   }

   bool plugin::params_get_value(clap_plugin_t const* p, clap_id id
    , double* value)
   {
      AudioUnitParameterValue v = 0;
      if (AudioUnitGetParameter(self(p)._unit, id, kAudioUnitScope_Global
         , 0, &v) != noErr)
         return false;
      *value = v;
      return true;
   }

   // An indexed parameter's value names, else the unit's own text where
   // it has one, else the number and its unit.
   bool plugin::params_value_to_text(clap_plugin_t const* p, clap_id id
    , double value, char* text, uint32_t size)
   {
      auto& s = self(p);
      auto const i = s.index_of(id);
      if (i < 0)
         return false;
      auto const& prm = s._params[i];
      auto const k = long(std::lround(value)) - long(prm.info.minValue);
      if (!prm.value_names.empty())
      {
         if (k < 0 || std::size_t(k) >= prm.value_names.size())
            return false;
         std::snprintf(text, size, "%s", prm.value_names[k].c_str());
         return true;
      }
      if (prm.info.flags & kAudioUnitParameterFlag_ValuesHaveStrings)
      {
         auto const v = AudioUnitParameterValue(value);
         AudioUnitParameterStringFromValue sv = {id, &v, nullptr};
         UInt32 svsize = sizeof(sv);
         if (AudioUnitGetProperty(s._unit
            , kAudioUnitProperty_ParameterStringFromValue
            , kAudioUnitScope_Global, 0, &sv, &svsize) == noErr
            && sv.outString)
         {
            std::snprintf(text, size, "%s", to_string(sv.outString).c_str());
            CFRelease(sv.outString);
            return true;
         }
      }
      if (prm.unit_name.empty())
         std::snprintf(text, size, "%.2f", value);
      else
         std::snprintf(text, size, "%.2f %s", value, prm.unit_name.c_str());
      return true;
   }

   bool plugin::params_text_to_value(clap_plugin_t const* p, clap_id id
    , char const* text, double* value)
   {
      auto& s = self(p);
      auto const i = s.index_of(id);
      if (i < 0)
         return false;
      auto const& prm = s._params[i];
      if (!prm.value_names.empty())
      {
         for (std::size_t k = 0; k != prm.value_names.size(); ++k)
         {
            if (prm.value_names[k] == text)
            {
               *value = prm.info.minValue + double(k);
               return true;
            }
         }
         return false;
      }
      auto const named =
         prm.info.flags & kAudioUnitParameterFlag_ValuesHaveStrings;
      if (named)
      {
         auto str = CFStringCreateWithCString(nullptr, text
          , kCFStringEncodingUTF8);
         AudioUnitParameterValueFromString vs = {id, str, 0};
         UInt32 vsize = sizeof(vs);
         auto const ok = AudioUnitGetProperty(s._unit
          , kAudioUnitProperty_ParameterValueFromString
          , kAudioUnitScope_Global, 0, &vs, &vsize) == noErr;
         if (str)
            CFRelease(str);
         if (ok)
         {
            *value = vs.outValue;
            return true;
         }
      }
      // A stepped parameter whose unit names its values but cannot read
      // them back: the value whose name it is.
      auto const lo = std::lround(prm.info.minValue);
      auto const hi = std::lround(prm.info.maxValue);
      if (named && is_stepped(prm.info) && hi - lo < 1024)
      {
         char name[256];
         for (auto k = lo; k <= hi; ++k)
         {
            if (params_value_to_text(p, id, double(k), name, sizeof(name))
               && !std::strcmp(name, text))
            {
               *value = double(k);
               return true;
            }
         }
      }

      char* end = nullptr;
      auto const v = std::strtod(text, &end);
      if (end == text)
         return false;
      *value = v;
      return true;
   }

   void plugin::params_flush(clap_plugin_t const* p
    , clap_input_events_t const* in, clap_output_events_t const* out)
   {
      auto& s = self(p);
      s.apply_events(in, false);
      s.push_changes(out);
   }

   ////////////////////////////////////////////////////////////////////////////
   // State: the unit's ClassInfo, as a binary property list
   ////////////////////////////////////////////////////////////////////////////
   bool plugin::state_save(clap_plugin_t const* p
    , clap_ostream_t const* stream)
   {
      auto& s = self(p);
      CFPropertyListRef plist = nullptr;
      UInt32 size = sizeof(plist);
      if (AudioUnitGetProperty(s._unit, kAudioUnitProperty_ClassInfo
         , kAudioUnitScope_Global, 0, &plist, &size) != noErr || !plist)
         return false;

      auto data = CFPropertyListCreateData(nullptr, plist
       , kCFPropertyListBinaryFormat_v1_0, 0, nullptr);
      CFRelease(plist);
      if (!data)
         return false;

      auto bytes = CFDataGetBytePtr(data);
      auto left = CFDataGetLength(data);
      bool ok = true;
      while (left > 0)
      {
         auto const n = stream->write(stream, bytes, uint64_t(left));
         if (n <= 0)
         {
            ok = false;
            break;
         }
         bytes += n;
         left -= n;
      }
      CFRelease(data);
      return ok;
   }

   bool plugin::state_load(clap_plugin_t const* p
    , clap_istream_t const* stream)
   {
      auto& s = self(p);
      std::vector<UInt8> bytes;
      UInt8 buf[4096];
      for (;;)
      {
         auto const n = stream->read(stream, buf, sizeof(buf));
         if (n < 0)
            return false;
         if (n == 0)
            break;
         bytes.insert(bytes.end(), buf, buf + n);
      }

      auto data = CFDataCreate(nullptr, bytes.data(), CFIndex(bytes.size()));
      if (!data)
         return false;
      auto plist = CFPropertyListCreateWithData(nullptr, data
       , kCFPropertyListImmutable, nullptr, nullptr);
      CFRelease(data);
      if (!plist)
         return false;
      auto const ok = AudioUnitSetProperty(s._unit
       , kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0
       , &plist, sizeof(plist)) == noErr;
      CFRelease(plist);
      if (!ok)
         return false;

      // The unit's listeners (its editor, and ours, which passes the
      // values to the host) learn of each parameter's new value, and the
      // host rereads them all.
      for (auto const& prm : s._params)
      {
         AudioUnitParameter ap = {
            s._unit, prm.id, kAudioUnitScope_Global, 0
         };
         AUParameterListenerNotify(nullptr, nullptr, &ap);
      }
      if (s._host_params)
         s._host_params->rescan(s._host, CLAP_PARAM_RESCAN_VALUES);
      return true;
   }

   void const* plugin::get_extension(clap_plugin_t const*, char const* id)
   {
      static clap_plugin_audio_ports_t const audio_ports =
         {audio_ports_count, audio_ports_get};
      static clap_plugin_latency_t const latency = {latency_get};
      static clap_plugin_note_ports_t const note_ports =
         {note_ports_count, note_ports_get};
      static clap_plugin_params_t const params = {
         params_count, params_get_info, params_get_value
       , params_value_to_text, params_text_to_value, params_flush
      };
      static clap_plugin_state_t const state = {state_save, state_load};
      static clap_plugin_gui_t const gui = {
         gui_is_api_supported, gui_get_preferred_api, gui_create
       , gui_destroy, gui_set_scale, gui_get_size, gui_can_resize
       , gui_get_resize_hints, gui_adjust_size, gui_set_size
       , gui_set_parent, gui_set_transient, gui_suggest_title
       , gui_show, gui_hide
      };

      if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS))
         return &audio_ports;
      if (!std::strcmp(id, CLAP_EXT_LATENCY))
         return &latency;
      if (!std::strcmp(id, CLAP_EXT_NOTE_PORTS))
         return &note_ports;
      if (!std::strcmp(id, CLAP_EXT_PARAMS))
         return &params;
      if (!std::strcmp(id, CLAP_EXT_STATE))
         return &state;
      if (!std::strcmp(id, CLAP_EXT_GUI))
         return &gui;
      return nullptr;
   }

   clap_plugin_t const* make_plugin(clap_host_t const* host
    , clap_plugin_descriptor_t const* descriptor, AudioComponent component)
   {
      return &(new plugin(host, descriptor, component))->clap;
   }
}
