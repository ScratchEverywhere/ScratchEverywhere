function(_recipe_metal-cpp_source)
	set(METALCPP_REF "807c2cf7d2df9d30117d1031049af75733f535a2")
	if(CL_REQ_VERSION)
		set(METALCPP_REF "${CL_REQ_VERSION}")
	endif()

	cl_import_source(
		NAME metal-cpp
		DOWNLOAD_ONLY
		REPO https://github.com/apple/metal-cpp.git
		REF ${METALCPP_REF}
	)
	if(CL_INSTALL_PREFIX)
		return()
	endif()

	add_library(metal-cpp INTERFACE)
	target_include_directories(metal-cpp INTERFACE $<BUILD_INTERFACE:${CL_SOURCE_DIR}>)
	target_link_libraries(metal-cpp INTERFACE "-framework Foundation" "-framework Metal" "-framework QuartzCore")
	add_library(deps::metal-cpp ALIAS metal-cpp)
endfunction()
