TARGETS = fss_console fss_manager worker

SOURCES = fss_console.cpp fss_manager.cpp worker.cpp

all: $(TARGETS)

fss_console: fss_console.cpp
	g++ -o $@ $^

fss_manager: fss_manager.cpp
	g++ -o $@ $^

worker: worker.cpp
	g++ -o $@ $^

clean:
	rm -f $(TARGETS)
