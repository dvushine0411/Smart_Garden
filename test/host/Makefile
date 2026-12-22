# =============================================================================
#  Kiểm thử trên máy tính (Linux/WSL) — không cần ESP32
#    make unit        : unit test phần lõi (engine, config, thẻ, JSON ThingsBoard)
#    make sim         : build firmware giả lập toàn hệ thống (shim Arduino/FreeRTOS)
#    make sim-tsan    : như trên + ThreadSanitizer (bắt data race giữa các Task)
#    make sim-asan    : như trên + AddressSanitizer/UBSan (bắt tràn bộ nhớ)
#    make scenarios   : chạy kịch bản tích hợp (cần Docker để bật MQTT broker)
#    make all-tests   : tất cả
#  Yêu cầu: đã chạy "pio pkg install -e esp32dev" (để có ArduinoJson & PubSubClient)
# =============================================================================
ROOT      := ../..
LIBDEPS   := $(ROOT)/.pio/libdeps/esp32dev
AJSON     := $(LIBDEPS)/ArduinoJson/src
PUBSUB    := $(LIBDEPS)/PubSubClient/src
BUILD     := build
CXX       ?= g++
PYTHON    ?= python3
CXXFLAGS  := -std=gnu++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-maybe-uninitialized

CORE_SRC  := $(ROOT)/src/config_rules.cpp $(ROOT)/src/card_list.cpp \
             $(ROOT)/src/control_engine.cpp $(ROOT)/src/cloud_protocol.cpp
FW_SRC    := $(wildcard $(ROOT)/src/*.cpp)
SIM_SRC   := $(FW_SRC) shim/shim.cpp sim_main.cpp $(PUBSUB)/PubSubClient.cpp
SIM_INC   := -Ishim -I$(ROOT)/include -I$(ROOT)/src -isystem $(AJSON) -isystem $(PUBSUB)

.PHONY: unit sim sim-tsan sim-asan scenarios scenarios-tsan all-tests clean check-deps

check-deps:
	@test -d $(AJSON) || (echo "Thieu thu vien: chay 'pio pkg install -e esp32dev' o thu muc goc du an" && exit 1)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/test_core: check-deps test_core.cpp $(CORE_SRC) | $(BUILD)
	$(CXX) $(CXXFLAGS) -fsanitize=address,undefined -I$(ROOT)/include -I$(ROOT)/src -isystem $(AJSON) \
	    test_core.cpp $(CORE_SRC) -o $@

unit: $(BUILD)/test_core
	./$(BUILD)/test_core

$(BUILD)/sim: check-deps $(SIM_SRC) $(wildcard shim/*.h) $(wildcard $(ROOT)/src/*.h) $(wildcard $(ROOT)/include/*.h) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(SIM_INC) $(SIM_SRC) -o $@ -lpthread

$(BUILD)/sim-tsan: check-deps $(SIM_SRC) | $(BUILD)
	$(CXX) $(CXXFLAGS) -fsanitize=thread $(SIM_INC) $(SIM_SRC) -o $@ -lpthread

$(BUILD)/sim-asan: check-deps $(SIM_SRC) | $(BUILD)
	$(CXX) $(CXXFLAGS) -fsanitize=address,undefined $(SIM_INC) $(SIM_SRC) -o $@ -lpthread

sim: $(BUILD)/sim
sim-tsan: $(BUILD)/sim-tsan
sim-asan: $(BUILD)/sim-asan

scenarios: sim
	$(PYTHON) scenarios.py --sim ./$(BUILD)/sim

all-tests: unit sim sim-tsan sim-asan
	$(PYTHON) scenarios.py --sim ./$(BUILD)/sim
	$(PYTHON) scenarios.py --sim ./$(BUILD)/sim-asan --quick
	$(PYTHON) scenarios.py --sim ./$(BUILD)/sim-tsan --quick

clean:
	rm -rf $(BUILD)
