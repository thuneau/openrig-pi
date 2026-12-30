# The OpenRig pedal engine as a static library. Shared by the kernel (Makefile) and the host tests.
# Set ENGINE to this directory, ENGINE_CC / ENGINE_AR to the compiler, ENGINE_OUT to an output folder.
ENGINE_FW  = $(ENGINE)/../../tonex-one/nam-a2/fw
ENGINE_SRC = dsp fx fx_twin fx_v16 fx_plate fx_spring comp cab_ir amp_sim acoustic feedback freeze dyneq \
             env_trig looper tuner spectrum preset_store dyneq_store eq_store ptype \
             controller_proto autosave flash_bk
ENGINE_DEP = $(ENGINE)/deps/tone3000-embedded
# section() and optimize() place and tune code for the pedal's memories. Neither applies here.
ENGINE_CFLAGS = -std=gnu11 -O3 -mcpu=cortex-a72 -ffreestanding -fno-math-errno -fno-strict-aliasing -fno-pie \
	-fno-stack-protector -mno-outline-atomics -U_FORTIFY_SOURCE -ffunction-sections -fdata-sections \
	-Wall -Wno-unused-function -Wno-attributes -DOPENRIG_PI=1 -DDSP_BLOCK_SIZE=24 -DNAM_A2LITE_MAX_BUFFER_SIZE=48 -DNAM_A2FULL_MAX_BUFFER_SIZE=48 \
	'-Dsection(x)=__unused__' '-Doptimize(x)=__unused__' \
	-I$(ENGINE)/include -I$(ENGINE) -I$(ENGINE_FW) $(ENGINE_EXTRA)
ENGINE_OBJ = $(addprefix $(ENGINE_OUT)/fw_,$(addsuffix .o,$(ENGINE_SRC))) \
	$(ENGINE_OUT)/pi_engine.o $(ENGINE_OUT)/pi_platform.o $(ENGINE_OUT)/pi_nam.o $(ENGINE_OUT)/pi_par.o $(ENGINE_OUT)/pi_main.o $(ENGINE_OUT)/pi_riff.o $(ENGINE_OUT)/fx_lush.o $(ENGINE_OUT)/fx_sweep.o $(ENGINE_OUT)/pi_store.o $(ENGINE_OUT)/pi_ir.o $(ENGINE_OUT)/pi_fx.o $(ENGINE_OUT)/pi_guard.o $(ENGINE_OUT)/nam_a2full.o $(ENGINE_OUT)/default_capture.o \
	$(ENGINE_OUT)/nam_a2lite.o $(ENGINE_OUT)/namb_reader.o
ENGINE_HDR = $(wildcard $(ENGINE_FW)/*.h $(ENGINE)/*.h $(ENGINE_DEP)/engines/cortex-a76/*/*.h) $(ENGINE)/engine.mk \
	$(ENGINE_DEP)/engines/cortex-m7/a2lite/nam_a2lite.h

$(ENGINE_OUT)/librigengine.a: $(ENGINE_OBJ)
	@rm -f $@
	@$(ENGINE_AR) crs $@ $^
$(ENGINE_OUT)/fw_%.o: $(ENGINE_FW)/%.c $(ENGINE_HDR)
	@mkdir -p $(ENGINE_OUT)
	@echo "  CC    $*"
	@$(ENGINE_CC) $(ENGINE_CFLAGS) -c -o $@ $<
$(ENGINE_OUT)/pi_main.o: $(ENGINE_FW)/main.c
$(ENGINE_OUT)/pi_%.o: $(ENGINE)/pi_%.c $(ENGINE_HDR)
	@mkdir -p $(ENGINE_OUT)
	@$(ENGINE_CC) $(ENGINE_CFLAGS) -Wextra -c -o $@ $<
$(ENGINE_OUT)/pi_ir.o: $(ENGINE)/pi_ir.c $(ENGINE_HDR)
	@mkdir -p $(ENGINE_OUT)
	@$(ENGINE_CC) $(ENGINE_CFLAGS) -Wextra -ffast-math -c -o $@ $<
$(ENGINE_OUT)/pi_guard.o: $(ENGINE)/pi_guard.S
	@mkdir -p $(ENGINE_OUT)
	@$(ENGINE_CC) $(ENGINE_CFLAGS) -c -o $@ $<
$(ENGINE_OUT)/fx_%.o: $(ENGINE)/fx_%.c $(ENGINE_HDR)
	@mkdir -p $(ENGINE_OUT)
	@$(ENGINE_CC) $(ENGINE_CFLAGS) -Wextra -O3 -ffast-math -c -o $@ $<
$(ENGINE_OUT)/default_capture.o: $(ENGINE)/default_capture.S $(ENGINE_DEP)/weights/a2lite.namb $(ENGINE_OUT)/capture.bin
	@mkdir -p $(ENGINE_OUT)
	@$(ENGINE_CC) $(ENGINE_CFLAGS) -Wa,-I$(ENGINE) '-DCAPTURE_BIN="$(ENGINE_OUT)/capture.bin"' -c -o $@ $<
# An A2 .nam file to test with: make CAPTURE=file.nam. Without one, the factory presets stay.
$(ENGINE_OUT)/capture.bin: $(CAPTURE) $(ENGINE)/nam2bin.py
	@mkdir -p $(ENGINE_OUT)
	@python3 $(ENGINE)/nam2bin.py $@ $(CAPTURE)
$(ENGINE_OUT)/nam_a2full.o: $(ENGINE_DEP)/engines/cortex-a76/a2full/nam_a2full.c
	@mkdir -p $(ENGINE_OUT)
	@$(ENGINE_CC) $(ENGINE_CFLAGS) -ffast-math -DNAM_A2FULL_BLOCK_HINT=24 -c -o $@ $<
# The vendor's recommended flags for its engine.
$(ENGINE_OUT)/nam_a2lite.o: $(ENGINE_DEP)/engines/cortex-a76/a2lite/nam_a2lite.c
	@mkdir -p $(ENGINE_OUT)
	@$(ENGINE_CC) $(ENGINE_CFLAGS) -ffast-math -DNAM_A2LITE_BLOCK_HINT=24 -c -o $@ $<
$(ENGINE_OUT)/namb_reader.o: $(ENGINE_DEP)/namb/namb_reader.c
	@mkdir -p $(ENGINE_OUT)
	@$(ENGINE_CC) $(ENGINE_CFLAGS) -c -o $@ $<
