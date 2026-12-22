DS ?= /opt/nvidia/deepstream/deepstream
PKGS := gstreamer-1.0 gstreamer-base-1.0 opencv4

CXXFLAGS := -Wall -fPIC -I$(DS)/sources/includes $(shell pkg-config --cflags $(PKGS))
LIBS := -shared $(shell pkg-config --libs $(PKGS)) \
        -L$(DS)/lib -lnvdsgst_meta -lnvds_meta -lnvbufsurface -Wl,-rpath,$(DS)/lib

TARGET := libgstretailcv.so

all: $(TARGET)

$(TARGET): gstretailcv.cpp gstretailcv.h Makefile
	$(CXX) $(CXXFLAGS) -o $@ gstretailcv.cpp $(LIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
