# Makefile for the 70Ge sort codes (src/*.cpp -> bin/*), built against the local CALib library.
#
#   make                 build every program in src/
#   make bin/CALibSort   build one program
#   make debug           clean rebuild with -g -O0 (for gdb)
#   make clean           remove bin/
#   make CALIB_DIR=...   use a CALib checkout other than ../CALib

# Directories
SRC_DIR := src
INC_DIR := include
BIN_DIR := bin

# CALib location (override on the command line, e.g. `make CALIB_DIR=~/CALib`)
CALIB_DIR ?= ../CALib
CALIB_INC := $(CALIB_DIR)/include
CALIB_LIB := $(CALIB_DIR)/lib

# Compiler and flags.
# -rpath bakes the absolute CALib lib directory into the executable so it runs without setting LD_LIBRARY_PATH.
# Note: LD_LIBRARY_PATH still takes precedence over it, so an installed copy in ~/.local/lib is used if listed there.
CXX        := g++
CXXFLAGS   := `root-config --cflags` -I./$(INC_DIR) -I$(CALIB_INC) -O2 -Wall -Wextra
LDFLAGS    := -L$(CALIB_LIB) -lCALib -Wl,-rpath,$(abspath $(CALIB_LIB)) \
              `root-config --libs` -lTreePlayer -lboost_program_options
DEBUGFLAGS := -g -O0

# One executable per source file: src/Foo.cpp -> bin/Foo
PROGRAMS := $(patsubst $(SRC_DIR)/%.cpp,$(BIN_DIR)/%,$(wildcard $(SRC_DIR)/*.cpp))

all: $(PROGRAMS)

# Target-specific variable: swaps -O2 for the debug flags, then rebuilds everything from scratch
debug: CXXFLAGS := $(filter-out -O2,$(CXXFLAGS)) $(DEBUGFLAGS)
debug: clean all

# Pattern rule: a program is rebuilt when its source, a local header, a CALib header or libCALib.so changes.
# $@ = the target (bin/Foo), $< = the first prerequisite (src/Foo.cpp).
$(BIN_DIR)/%: $(SRC_DIR)/%.cpp $(wildcard $(INC_DIR)/*.hpp) $(wildcard $(CALIB_INC)/*.hpp) $(CALIB_LIB)/libCALib.so
	@mkdir -p $(BIN_DIR)
	$(CXX) $(CXXFLAGS) -o $@ $< $(LDFLAGS)

# Build CALib first if the library is missing (it is not rebuilt here when its sources change: run make in CALib for that)
$(CALIB_LIB)/libCALib.so:
	$(MAKE) -C $(CALIB_DIR)

clean:
	rm -rf $(BIN_DIR)

.PHONY: all debug clean
