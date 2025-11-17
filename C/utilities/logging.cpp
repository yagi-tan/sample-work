#include "utilities.h"

#ifndef PICO_BUILD
void logger_exit() {
	spdlog::shutdown();
}

bool logger_init() {
	try {
		std::vector<spdlog::sink_ptr> sinks;
		spdlog::sink_ptr sink;
		
		sink = std::make_shared<spdlog::sinks::stdout_sink_mt>();
		sink->set_level(spdlog::level::info);
		sink->set_pattern("[%L] %v");								//check 'tweakme.h' for config
		sinks.push_back(sink);
		
		sink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>("logs/main.log", 1024 * 1024 * 8, 4);
		sink->set_level(spdlog::level::trace);
		sink->set_pattern("%Y%m%dT%H%M%S,%e [%L] %v");				//check 'tweakme.h' for config
		sinks.push_back(sink);
		
		std::shared_ptr<spdlog::logger> logger = std::make_shared<spdlog::logger>("log", sinks.begin(),
			sinks.end());
		logger->flush_on(spdlog::level::trace);						//set level at CMakeLists.txt instead
		logger->set_level(spdlog::level::trace);
		spdlog::set_default_logger(logger);							//we'll be using macro
	}
	catch (const spdlog::spdlog_ex &ex) {
		printf("Error initializing logging facility: %s.\n", ex.what());
		return false;
	}
	
	return true;
}
#endif

int fx() {
	const std::string &out = fmt::format("hello{:d}\n", 2);
	printf("%s", out.c_str());
	printf("Hello there\n");
	
	logger<LOG_LEVEL_TRACE>("lvl 0:{}", 0);
	logger<LOG_LEVEL_DEBUG>("lvl 1:{}", 1);
	logger<LOG_LEVEL_INFO>("lvl 2");
	
	return 0;
}
