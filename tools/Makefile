# ONet standalone test: build and run from this folder (tools/)
#   make            build ./onet_test
#   make run        run it (writes face_onet.jpg here)
#   make run-notr   run without the transpose (writes face_onet_notr.jpg)
PKGS := opencv4

CXXFLAGS := -Wall $(shell pkg-config --cflags $(PKGS))
LIBS := $(shell pkg-config --libs $(PKGS))

TARGET := onet_test

all: $(TARGET)

$(TARGET): onet_test.cpp Makefile
	$(CXX) $(CXXFLAGS) -o $@ onet_test.cpp $(LIBS)

run: $(TARGET)
	./$(TARGET)

run-notr: $(TARGET)
	./$(TARGET) --no-transpose

clean:
	rm -f $(TARGET) face_onet.jpg face_onet_notr.jpg

.PHONY: all run run-notr clean
