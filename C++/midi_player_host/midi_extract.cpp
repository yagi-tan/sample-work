#include "midi_extract.h"
#include "utilities.h"

#include <MidiFile.h>

#include <cctype>
#include <cmath>
#include <map>
#include <utility>

struct channel_evt {
	double ts;
	int key;
	bool on;
};

static std::vector<std::vector<channel_evt>> track_chan_evts;		//per track-channel; use map for index
static std::map<std::pair<int, int>, uint8_t> track_chan_map;

//! Helper function to calculate frequency based on MIDI note number. Refer to
//! https://en.wikipedia.org/wiki/Piano_key_frequencies.
//! @param[in] key MIDI note number.
//! @return Frequency, in mHz.
static inline uint32_t calc_freq(int key) {
	//69 is A4 note in MIDI
	return static_cast<uint32_t>(std::pow(2.0, (key - 69) / 12.0) * 440.0 * 1e3);
}

//! Helper function to calculate tone duration.
//! @param[in] start Tone start timestamp, in secs.
//! @param[in] end Tone end timestamp, in secs. Should be > \b start.
//! @return Duration, in usecs.
static inline uint32_t calc_dur(double start, double end) {
	if (start >= end) [[unlikely]] {
		logger<LOG_LEVEL_ERROR>("Invalid start:{:f}->end:{:f} when calculating duration.\n", start, end);
		return 0u;
	}

	return static_cast<uint32_t>((end - start) * 1e6);
}

//! Tries to find sequence name in track, usually first track.
//! @param[in] evts Event list in track.
//! @return Sequence name, or "&lt;NO_NAME&gt;" if no such event is found.
static std::string find_title(const smf::MidiEventList &evts) {
	for (int i = 0; i < evts.size(); ++i) {
		const auto &evt = evts[i];
		
		if (evt.isTrackName()) {
			const std::string &str = evt.getMetaContent();
			
			for (size_t j = 0u; j < str.size(); ++j) {
				const uint8_t c = str[j];
				
				//! @todo Not valid to Unicode or locale-specific multibyte characters.
				if (isprint(c) && !isblank(c)) {
					return str;
				}
			}
			
			logger<LOG_LEVEL_WARN>("MIDI title found but empty; defaulting to \"<NO_NAME>\".\n");
			return "<NO_NAME>";
		}
	}
	
	logger<LOG_LEVEL_WARN>("MIDI title not found; defaulting to \"<NO_NAME>\".\n");
	
	return "<NO_NAME>";
}

//! Manages \ref track_chan_evts addition.
//! @param[in] track Track index.
//! @param[in] chan Channel found in specific track.
//! @return Tone list as per track-channel.
static std::vector<channel_evt>& get_evts(int track, int chan) {
	static uint8_t track_chan_idx = 0u;
	const auto &key = std::make_pair(track, chan);

	auto iter = track_chan_map.find(key);
	if (iter == track_chan_map.end()) {
		iter = track_chan_map.emplace(key, track_chan_idx++).first;
		track_chan_evts.emplace_back();
	}

	return track_chan_evts[iter->second];
}

//! Processes single event sequence.
//! @param[in] track Track index.
//! @param[in] chan Channel found in specific track.
//! @param[in] total_dur Overall MIDI file duration, in secs.
//! @param[in] evts Event sequence.
//! @param[out] tones PWM tone sequence.
static void proc_evts(int track, int chan, double total_dur, const std::vector<channel_evt> &evts,
std::vector<pwm_tone_t> &tones) {
	const channel_evt *prev_evt = nullptr;

	for (size_t idx = 0u; idx < evts.size(); ++idx) {
		const channel_evt &evt = evts[idx];

		if (evt.on) {
			if (prev_evt) [[likely]] {
				if (prev_evt->on) {
					if (prev_evt->key == evt.key) {
						logger<LOG_LEVEL_WARN>(
							"Got repeating on note:{:d} at track:{:d} chan:{:d} idx:{:d}.\n", evt.key, track,
							chan, idx);
					}
					else {
						logger<LOG_LEVEL_WARN>(
							"Got note on while note:{:d} already on at track:{:d} chan:{:d} idx:{:d}.\n",
							prev_evt->key, track, chan, idx);

						tones.emplace_back(pwm_tone_t{
							.dur = calc_dur(prev_evt->ts, evt.ts),
							.freq = calc_freq(prev_evt->key)
						});
						prev_evt = &evt;
					}
				}
				else [[likely]] {
					if (prev_evt->ts < evt.ts) {
						logger<LOG_LEVEL_DEBUG>(
							"Add silence between {:f} and {:f} at track:{:d} chan:{:d}.\n", prev_evt->ts,
							evt.ts, track, chan);

						tones.emplace_back(pwm_tone_t{
							.dur = calc_dur(prev_evt->ts, evt.ts),
							.freq = 0u
						});
					}

					prev_evt = &evt;
				}
			}
			else {													//possible only at the start
				prev_evt = &evt;
			}
		}
		else {
			if (prev_evt) [[likely]] {
				if (prev_evt->on) [[likely]] {
					if (prev_evt->key == evt.key) [[likely]] {		//check if on/off event key matches
						tones.emplace_back(pwm_tone_t{
							.dur = calc_dur(prev_evt->ts, evt.ts),
							.freq = calc_freq(evt.key)
						});
						prev_evt = &evt;
					}
					else {
						logger<LOG_LEVEL_WARN>("Got stray off note:{:d} at track:{:d} chan:{:d} idx:{:d}.\n",
							evt.key, track, chan, idx);
					}
				}
				else {
					logger<LOG_LEVEL_WARN>("Got repeating off note:{:d} at track:{:d} chan:{:d} idx:{:d}.\n",
						prev_evt->key, track, chan, idx);
				}
			}
			//got note off event while there's no active event. possible only at the start
			else {
				logger<LOG_LEVEL_WARN>("Got stray off note:{:d} at track:{:d} chan:{:d} idx:{:d}.\n", track,
					evt.key, chan, idx);
			}
		}
	}

	prev_evt = &evts.back();
	if (prev_evt->ts < total_dur) {
		if (prev_evt->on) {											//handle unoff'd last note
			logger<LOG_LEVEL_WARN>("Got unoff'd last note at track:{:d} chan:{:d}.\n", track, chan);
			tones.emplace_back(pwm_tone_t{
				.dur = calc_dur(prev_evt->ts, total_dur),
				.freq = calc_freq(prev_evt->key)
			});
		}
		else {														//add silence till end of file
			logger<LOG_LEVEL_DEBUG>("Add silence till end of file at track:{:d} chan:{:d}.\n", track, chan);
			tones.emplace_back(pwm_tone_t{
				.dur = calc_dur(prev_evt->ts, total_dur),
				.freq = 0u
			});
		}
	}
}

//! Processes single track in MIDI file.
//! @param[in] evts Event list in track.
//! @param[in] track Track index.
static void proc_track(const smf::MidiEventList &evts, int track) {
	for (int idx = 0; idx < evts.getSize(); ++idx) {
		const smf::MidiEvent &evt = evts[idx];

		if (evt.isNote()) {
			std::vector<channel_evt> &chan_evts = get_evts(track, evt.getChannelNibble());
			chan_evts.emplace_back(channel_evt{
				.ts = evt.seconds,
				.key = evt.getKeyNumber(),
				.on = evt.isNoteOn()
			});
		}
	}
}

//! Processes MIDI file by extracting tones from track-channels.
//! @param[in] path MIDI file path.
//! @param[out] title MIDI file title metadata, if any.
//! @param[out] chan_tones Extracted track-channel tones.
//! @return True if no error has occurred (MIDI file path is valid).
bool proc_midi(const char *path, std::string &title, std::vector<std::vector<pwm_tone_t>> &chan_tones) {
	smf::MidiFile mf;
	double total_dur;

	//extract MIDI info
	//**********************************************************************************
	if (!mf.read(path)) {
		logger<LOG_LEVEL_ERROR>("Error initialising MIDI reader with file '{:s}'.\n", path);
		return false;
	}

	mf.doTimeAnalysis();
	mf.linkNotePairsFIFO();
	total_dur = mf.getFileDurationInSeconds();
	title = find_title(mf[0u]);

	logger<LOG_LEVEL_INFO>("MIDI:\n");
	logger<LOG_LEVEL_INFO>("\tname:{:s} length:{:f}s trackQt:{:d}\n", mf.getFilename(), total_dur,
		mf.getTrackCount());
	logger<LOG_LEVEL_INFO>("\ttick state:{:d} quarter:{:d}\n", mf.getTickState(),
		mf.getTicksPerQuarterNote());
	//**********************************************************************************

	for (int track = 0; track < mf.getTrackCount(); ++track) {
		const smf::MidiEventList &evts = mf[track];
		proc_track(evts, track);
	}

	for (auto iter = track_chan_map.cbegin(); iter != track_chan_map.cend(); ++iter) {
		const auto key = iter->first;
		const auto evts = track_chan_evts[iter->second];

		logger<LOG_LEVEL_INFO>("track:{:d} channel:{:d} index:{:d} count:{:d}\n", key.first, key.second,
			iter->second, evts.size());
		for (auto evt = evts.cbegin(); evt != evts.cend(); ++evt) {
			logger<LOG_LEVEL_DEBUG>("\tts:{:f} key:{:d} on:{}\n", evt->ts, evt->key, evt->on);
		}

		std::vector<pwm_tone_t> tones;
		proc_evts(key.first, key.second, total_dur, evts, tones);
		chan_tones.emplace_back(std::move(tones));
	}

	return true;
}
