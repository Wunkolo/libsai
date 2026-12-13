cmake_minimum_required( VERSION 3.8.0 )
project( sai )

set( CMAKE_CXX_STANDARD 20 )
set( CMAKE_CXX_STANDARD_REQUIRED ON )
set( CMAKE_CXX_EXTENSIONS OFF )

set( CMAKE_COLOR_MAKEFILE ON )
set( CMAKE_VERBOSE_MAKEFILE ON )
set( CMAKE_EXPORT_COMPILE_COMMANDS ON )

option( BUILD_SHARED_LIBS "Build using shared libraries" OFF )

# This provides standard installation directory variables.
include(GNUInstallDirs)

# Determine if we're built as a subproject (using add_subdirectory)
# or if this is the master project.
set( MASTER_PROJECT OFF )
if( CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR )
	set( MASTER_PROJECT ON )
endif()

# Create Universal Binary on macOS
set( CMAKE_OSX_ARCHITECTURES "arm64;x86_64" )

if( MSVC )
	add_compile_options(
		/MP # Parallel builds 
		/permissive- # Stricter C++ conformance

		# Warnings
		/W3

		# Consider these warnings as errors
		/we4018 # 'expression': signed/unsigned mismatch
		/we4062 # Enumerator 'identifier' in a switch of enum 'enumeration' is not handled
		/we4101 # 'identifier': unreferenced local variable
		/we4265 # 'class': class has virtual functions, but destructor is not virtual
		/we4305 # 'context': truncation from 'type1' to 'type2'
		/we4388 # 'expression': signed/unsigned mismatch
		/we4389 # 'operator': signed/unsigned mismatch

		/we4456 # Declaration of 'identifier' hides previous local declaration
		/we4457 # Declaration of 'identifier' hides function parameter
		/we4458 # Declaration of 'identifier' hides class member
		/we4459 # Declaration of 'identifier' hides global declaration

		/we4505 # 'function': unreferenced local function has been removed
		/we4547 # 'operator': operator before comma has no effect; expected operator with side-effect
		/we4549 # 'operator1': operator before comma has no effect; did you intend 'operator2'?
		/we4555 # Expression has no effect; expected expression with side-effect
		/we4715 # 'function': not all control paths return a value
		/we4834 # Discarding return value of function with 'nodiscard' attribute
		/we5038 # data member 'member1' will be initialized after data member 'member2'
		/we5245 # 'function': unreferenced function with internal linkage has been removed

	)
elseif( CMAKE_COMPILER_IS_GNUCXX OR CMAKE_CXX_COMPILER_ID MATCHES "Clang" )
	add_compile_options(
		-Wall
		-Warray-bounds
		-Wextra
		-Wimplicit-fallthrough
		-Wmissing-declarations
		-Wmissing-declarations
		-Wmissing-field-initializers
		-Wno-attributes
		-Wno-invalid-offsetof
		-Wno-unused-parameter
		-Wreorder
		-Wshadow
		-Wsign-compare
		-Wswitch
		-Wuninitialized
		-Wunused-function
		-Wunused-result
		-Wunused-variable
	)
endif()

### libsai
add_library(
	sai
	source/document.cpp
	source/ifstream.cpp
	source/ifstreambuf.cpp
	source/keys.cpp
	source/sai.cpp
	source/sai2.cpp
	source/virtualfileentry.cpp
	source/virtualfilesystem.cpp
	source/virtualpage.cpp
)
target_include_directories(
	sai
	PUBLIC
	include
)

if( MASTER_PROJECT )
	### Thumbnail-Sai1 sample
	add_executable(
		Thumbnail-Sai1
		samples/Thumbnail-Sai1.cpp
		samples/stb_image_write.c
	)
	target_link_libraries(
		Thumbnail-Sai1
		PRIVATE
		sai
	)


	### Thumbnail-Sai2 sample
	add_executable(
		Thumbnail-Sai2
		samples/Thumbnail-Sai2.cpp
		samples/stb_image_write.c
		samples/stb_image.c
	)
	target_link_libraries(
		Thumbnail-Sai2
		PRIVATE
		sai
	)

	### Canvas entry structure sample
	add_executable(
		CanvasEntries
		samples/CanvasEntries.cpp
	)
	target_link_libraries(
		CanvasEntries
		PRIVATE
		sai
	)

	### Decryption sample
	add_executable(
		Decrypt
		samples/Decrypt.cpp
	)
	target_link_libraries(
		Decrypt
		PRIVATE
		sai
	)

	### VFS tree sample
	add_executable(
		Tree
		samples/Tree.cpp
	)

	target_link_libraries(
		Tree
		PRIVATE
		sai
	)

	### Document sample
	add_executable(
		Document
		samples/Document.cpp
		samples/stb_image_write.c
	)

	target_link_libraries(
		Document
		PRIVATE
		sai
	)

	install(
		TARGETS sai
		DESTINATION ${CMAKE_INSTALL_LIBDIR}
	)

	install(
		FILES include/sai.hpp
			  include/sai2.hpp
			  include/util.hpp
		DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/sai
	)

endif()


