LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE    := audiofx
LOCAL_SRC_FILES := dc_main.cpp profiles.cpp
LOCAL_LDLIBS    := -llog -lEGL -lGLESv2 -ldl -landroid
LOCAL_CPPFLAGS  := -std=c++17 -O2 -fvisibility=hidden -fno-exceptions -fno-rtti
include $(BUILD_SHARED_LIBRARY)

include $(CLEAR_VARS)
LOCAL_MODULE    := injector
LOCAL_SRC_FILES := injector.cpp
LOCAL_LDLIBS    := -llog -ldl
LOCAL_CPPFLAGS  := -std=c++17 -O2 -fno-exceptions -fno-rtti
include $(BUILD_EXECUTABLE)
