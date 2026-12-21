SDK_DEMO_PATH := $(abspath .)
BL_SDK_BASE := $(abspath ../bouffalo_sdk)
export BL_SDK_BASE
CHIP ?= bl616cl
BOARD ?= bl616cldk
include $(BL_SDK_BASE)/project.build

ifeq ($(OS),Windows_NT)
cmake_definition += -DCMAKE_MAKE_PROGRAM="$(subst \,/,$(MAKE))"
endif
