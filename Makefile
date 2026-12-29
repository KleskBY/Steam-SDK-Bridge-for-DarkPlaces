# Linux build of the bridge: x64/Linux/steambridge64.so
# Needs g++ with C++17 and the Steamworks SDK unpacked in sdk/, see README.md.

SDK      ?= sdk
OUT      ?= x64/Linux
CXX      ?= g++
CXXFLAGS ?= -O2 -g
STRIP    ?= strip

STEAMLIB := $(SDK)/redistributable_bin/linux64
SOURCES  := $(wildcard bridge/*.cpp)
OBJECTS  := $(SOURCES:bridge/%.cpp=$(OUT)/%.o)
TARGET   := $(OUT)/steambridge64.so

FLAGS := -std=c++17 -fPIC -fvisibility=hidden -fvisibility-inlines-hidden -Wall -Wno-unknown-pragmas -DNDEBUG -I$(SDK) -I$(SDK)/public/steam

# $ORIGIN: libsteam_api.so is found beside the bridge, wherever the game is installed.
# The C++ runtime goes in, so the player's own version does not matter.
LINK := -shared -static-libstdc++ -static-libgcc -Wl,--no-undefined -Wl,--exclude-libs,ALL -Wl,-rpath,'$$ORIGIN'

all: $(TARGET) $(OUT)/libsteam_api.so

$(TARGET): $(OBJECTS)
	$(CXX) $(LINK) -o $@ $^ -L$(STEAMLIB) -lsteam_api
	$(STRIP) --strip-unneeded $@

$(OUT)/%.o: bridge/%.cpp $(wildcard bridge/*.h) Makefile | $(OUT)
	$(CXX) $(FLAGS) $(CXXFLAGS) -c $< -o $@

$(OUT)/libsteam_api.so: $(STEAMLIB)/libsteam_api.so | $(OUT)
	cp $< $@

$(OUT):
	mkdir -p $@

clean:
	rm -f $(OBJECTS) $(TARGET) $(OUT)/libsteam_api.so

.PHONY: all clean
