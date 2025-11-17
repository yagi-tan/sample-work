#include "midi_extract.h"
#include "usb_xfer.h"
#include "utilities.h"

#include <cstdio>
#include <fstream>
#include <vector>

//! Limit MIDI data to avoid consuming device memory too much.
constexpr const size_t MAX_DATA_SZ = 8u * 1024u;
//! Maximum channel count supported by device based on how many buzzer will be made available.
constexpr const size_t MAX_CHAN_QT = 4u;

static std::vector<std::vector<pwm_tone_t>> chan_tones;
static std::vector<size_t> chan_szs;
static size_t chan_total_sz = 0u;
static std::string title;

//! Generates C header file with tones data and properties.
//! @param[in] path Path to to-be-generated C header file output. File to be truncated if currently exists.
//! @return True if file is written successfully.
static bool gen_data_header(const char *path) {
	std::ofstream fstrm(path, std::ios::out | std::ios::binary | std::ios::trunc);
	size_t i;
	
	if (!fstrm) {
		logger<LOG_LEVEL_ERROR>("Error opening file '{}' for C header output.\n", path);
		return false;
	}
	
	fstrm << "#ifndef DEFAULT_TONES_H\n#define DEFAULT_TONES_H\n\n";
	fstrm << "#include <stdint.h>\n\n";
	
	fstrm << "//! Default tone title.\n";
	fstrm << "static const char default_title[] = \"" << title << "\";\n\n";
	
	fstrm << "//! Default tone data length per channel.\n";
	fstrm << "static const uint16_t default_tone_len[" << chan_szs.size() << "] = { ";
	for (i = 0u; i < chan_szs.size(); ++i) {
		if (i) {
			fstrm << ", ";
		}
		fstrm << chan_szs[i];
	}
	fstrm << " };\n\n";
	
	fstrm << "//! Default tone data.\n";
	fstrm << "static const uint8_t default_tones[" << chan_total_sz << "] = {\n";
	i = 0u;
	for (auto iter_chan = chan_tones.cbegin(); iter_chan != chan_tones.cend(); ++iter_chan) {
		for (auto iter_tone = iter_chan->cbegin(); iter_tone != iter_chan->cend(); ++iter_tone) {
			if (!i) [[unlikely]] {
				fstrm << "\t";
			}
			else if (i % 3u) [[likely]] {
				fstrm << ", ";
			}
			else {
				fstrm << ",\n\t";
			}
			++i;
			
			auto data = reinterpret_cast<const uint8_t*>(&*iter_tone);
			for (size_t j = 0u; j < sizeof(pwm_tone_t); ++j) {
				fstrm << (j ? ", " : "") << (uint32_t) data[j];
			}
		}
	}
	fstrm << "\n};\n\n";
	
	fstrm << "#endif\n";
	
	return true;
}

int main(int argc, char **args) {
	bool result = true;
	
	if ((argc != 3) && (argc != 4)) {
		printf("Usage:\n\t%s <MIDI file path> <USB device vendor ID> <USB device product ID>\n", args[0u]);
		printf("\tor\n");
		printf("\t%s <MIDI file path> <C header file path for tone data output>\n", args[0u]);
		return 0;
	}
	
	if (!logger_init()) [[unlikely]] {
		return -1;
	}
	
	uint16_t vendor = 0u, product = 0u;
	if (argc == 4) {
		if (convert_to(args[2u], vendor) && convert_to(args[3u], product)) [[likely]] {}
		else {
			logger<LOG_LEVEL_ERROR>("Invalid USB device vendor/product ID.\n");
			result = false;
		}
	}
	
	if (result) [[likely]] {
		if (proc_midi(args[1u], title, chan_tones)) [[likely]] {
			if (chan_tones.size() > MAX_CHAN_QT) {					//prepares tones data for file/USB output
				logger<LOG_LEVEL_WARN>("Channel count '{:d}' over max, truncated.\n", chan_tones.size());
				chan_tones.resize(MAX_CHAN_QT);
			}
			for (const auto &tones : chan_tones) {					//calculate entire channel size
				const size_t sz = tones.size() * sizeof(pwm_tone_t);
				chan_szs.push_back(sz);
				chan_total_sz += sz;
			}
			if (chan_total_sz > MAX_DATA_SZ) {
				logger<LOG_LEVEL_ERROR>("Total channel data size '{:d}' over limit.\n", chan_total_sz);
				result = false;
			}
		}
		else {
			result = false;
		}
	}
	
	if (result) [[likely]] {
		for (size_t idx = 0u; idx < chan_tones.size(); ++idx) {
			const auto &tones = chan_tones[idx];
			
			logger<LOG_LEVEL_INFO>("tone[{:d}] count:{:d}:\n", idx, tones.size());
			for (auto iter = tones.cbegin(); iter != tones.cend(); ++iter) {
				logger<LOG_LEVEL_DEBUG>("\tdur:{:d} freq:{:d}\n", iter->dur, iter->freq);
			}
		}
		
		if (argc == 3) {
			result = gen_data_header(args[2u]);
		}
		else if (argc == 4) {
			result = xfer_data(vendor, product, title, chan_tones, chan_szs, chan_total_sz);
		}
	}
	
	logger_exit();
	
	return (int) !result;
}
