# SPIRV-Cross, used by libplacebo to make HLSL shaders for Direct3D 11

SPIRV_CROSS_VERSION := vulkan-sdk-1.4.370.0
SPIRV_CROSS_URL := $(GITHUB)/KhronosGroup/SPIRV-Cross/archive/refs/tags/$(SPIRV_CROSS_VERSION).tar.gz

ifeq ($(call need_pkg,"spirv-cross-c >= 0.29.0"),)
PKGS_FOUND += spirv-cross
endif

$(TARBALLS)/SPIRV-Cross-$(SPIRV_CROSS_VERSION).tar.gz:
	$(call download_pkg,$(SPIRV_CROSS_URL),spirv-cross)

.sum-spirv-cross: SPIRV-Cross-$(SPIRV_CROSS_VERSION).tar.gz

spirv-cross: SPIRV-Cross-$(SPIRV_CROSS_VERSION).tar.gz .sum-spirv-cross
	$(UNPACK)
	# the static library needs the other ones it is made of
	sed -i.orig -e 's,-lspirv-cross-c$$,-lspirv-cross-c -lspirv-cross-hlsl -lspirv-cross-glsl -lspirv-cross-core -lstdc++,' \
		$(UNPACK_DIR)/pkg-config/spirv-cross-c.pc.in
	$(MOVE)

SPIRV_CROSS_CONF := -DSPIRV_CROSS_STATIC=ON -DSPIRV_CROSS_SHARED=OFF \
	-DSPIRV_CROSS_CLI=OFF -DSPIRV_CROSS_ENABLE_TESTS=OFF \
	-DSPIRV_CROSS_ENABLE_MSL=OFF -DSPIRV_CROSS_ENABLE_CPP=OFF \
	-DSPIRV_CROSS_ENABLE_REFLECT=OFF -DSPIRV_CROSS_ENABLE_UTIL=OFF

.spirv-cross: spirv-cross toolchain.cmake
	$(CMAKECLEAN)
	$(HOSTVARS_CMAKE) $(CMAKE) $(SPIRV_CROSS_CONF)
	+$(CMAKEBUILD)
	$(CMAKEINSTALL)
	touch $@
