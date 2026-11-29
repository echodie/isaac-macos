# angle built for metal alone, as its gn build makes it with abseil, perfetto and the astc encoder
# off; the source lists below are gn's for that configuration at this commit
set(ANGLE_COMMIT 8e47348c05c08f925b29dc055ba9d89d4d71a7fa)
set(ANGLE_COMMIT_DATE "2026-11-19 03:20:35 -0800")
set(ANGLE_GEN "${CMAKE_BINARY_DIR}/angle")

FetchContent_Declare(angle
  URL https://github.com/google/angle/archive/${ANGLE_COMMIT}.tar.gz
  URL_HASH SHA256=58d9c1a7b2ae2502e2a7eafd737ad859493b1468dde30aba36b20d19c7d7b197)
FetchContent_MakeAvailable(angle)

# angle compresses program binaries through chromium's zlib wrapper, here over the system's zlib.
# chromium's git hands out single files as base64
set(CHROMIUM_ZLIB_COMMIT 02826dbec8efeccfcd8960142c75fd704f0ddd03)
foreach(file compression_utils_portable.cc:a5c162b225693563ea2f63bffef49f13a1093339622597a43006c5e0c0a0a690
             compression_utils_portable.h:fb54bceacf43f063a6848a307e8776feb8536db1ec7e934dc6009c444dc7a6c4)
  string(REPLACE ":" ";" file "${file}")
  list(GET file 0 name)
  list(GET file 1 hash)
  file(DOWNLOAD "https://chromium.googlesource.com/chromium/src/third_party/zlib/+/${CHROMIUM_ZLIB_COMMIT}/google/${name}?format=TEXT"
    "${ANGLE_GEN}/${name}.base64" EXPECTED_HASH SHA256=${hash})
  if("${ANGLE_GEN}/${name}.base64" IS_NEWER_THAN "${ANGLE_GEN}/${name}")
    execute_process(COMMAND base64 -D -i "${ANGLE_GEN}/${name}.base64" -o "${ANGLE_GEN}/${name}" COMMAND_ERROR_IS_FATAL ANY)
  endif()
endforeach()

# what gn generates: the commit, the version that keys cached program binaries, and the internal
# shaders compiled into a library the backend embeds
string(SUBSTRING "${ANGLE_COMMIT}" 0 12 ANGLE_COMMIT_HASH)
string(MD5 ANGLE_PROGRAM_VERSION "${ANGLE_COMMIT}")
file(CONFIGURE OUTPUT "${ANGLE_GEN}/angle_commit.h" CONTENT [[
#define ANGLE_COMMIT_HASH "@ANGLE_COMMIT_HASH@"
#define ANGLE_COMMIT_HASH_SIZE 12
#define ANGLE_COMMIT_DATE "@ANGLE_COMMIT_DATE@"
#define ANGLE_COMMIT_POSITION 1
]])
file(CONFIGURE OUTPUT "${ANGLE_GEN}/ANGLEShaderProgramVersion.h" CONTENT [[
#define ANGLE_PROGRAM_VERSION "@ANGLE_PROGRAM_VERSION@"
#define ANGLE_PROGRAM_VERSION_HASH_SIZE 16
]])
file(CONFIGURE OUTPUT "${ANGLE_GEN}/mtl_internal_shaders_metallib.h" CONTENT [[
static constexpr uint8_t gDefaultMetallib[] = {
#embed "mtl_internal_shaders.metallib"
};
]])

set(ANGLE_SHADERS "${angle_SOURCE_DIR}/src/libANGLE/renderer/metal/shaders/mtl_internal_shaders_autogen.metal")
add_custom_command(OUTPUT "${ANGLE_GEN}/mtl_internal_shaders.metallib"
  COMMAND xcrun -sdk macosx metal -c "${ANGLE_SHADERS}" -o "${ANGLE_GEN}/mtl_internal_shaders.air" --std=macos-metal2.1 -mmacosx-version-min=10.14
  COMMAND xcrun -sdk macosx metallib "${ANGLE_GEN}/mtl_internal_shaders.air" -o "${ANGLE_GEN}/mtl_internal_shaders.metallib"
  DEPENDS "${ANGLE_SHADERS}"
  COMMENT "compiling angle's metal shaders"
  VERBATIM)

set(ANGLE_COMMON_SOURCES
  src/common/CompiledShaderState.cpp
  src/common/Float16ToFloat32.cpp
  src/common/MemoryBuffer.cpp
  src/common/PackedEGLEnums_autogen.cpp
  src/common/PackedEnums.cpp
  src/common/PackedGLEnums_autogen.cpp
  src/common/PoolAlloc.cpp
  src/common/SimpleMutex.cpp
  src/common/WorkerThread.cpp
  src/common/aligned_memory.cpp
  src/common/android_util.cpp
  src/common/angle_version_info.cpp
  src/common/angleutils.cpp
  src/common/apple_platform_utils.mm
  src/common/backtrace_utils_noop.cpp
  src/common/base/anglebase/sha1.cc
  src/common/base/anglebase/trace_event/trace_categories.cc
  src/common/debug.cpp
  src/common/entry_points_enum_autogen.cpp
  src/common/event_tracer.cpp
  src/common/gl/cgl/FunctionsCGL.cpp
  src/common/mathutil.cpp
  src/common/matrix_utils.cpp
  src/common/platform_helpers.cpp
  src/common/string_utils.cpp
  src/common/system_utils.cpp
  src/common/system_utils_apple.cpp
  src/common/system_utils_mac.cpp
  src/common/system_utils_posix.cpp
  src/common/third_party/xxhash/src/xxhash.c
  src/common/tls.cpp
  src/common/uniform_type_info_autogen.cpp
  src/common/utilities.cpp
  src/compiler/preprocessor/DiagnosticsBase.cpp
  src/compiler/preprocessor/DirectiveHandlerBase.cpp
  src/compiler/preprocessor/DirectiveParser.cpp
  src/compiler/preprocessor/Input.cpp
  src/compiler/preprocessor/Lexer.cpp
  src/compiler/preprocessor/Macro.cpp
  src/compiler/preprocessor/MacroExpander.cpp
  src/compiler/preprocessor/Preprocessor.cpp
  src/compiler/preprocessor/Token.cpp
  src/compiler/preprocessor/preprocessor_lex_autogen.cpp
  src/compiler/preprocessor/preprocessor_tab_autogen.cpp
  src/image_util/AstcDecompressorNoOp.cpp
  src/image_util/copyimage.cpp
  src/image_util/imageformats.cpp
  src/image_util/loadimage.cpp
  src/image_util/loadimage_astc.cpp
  src/image_util/loadimage_etc.cpp
  src/image_util/loadimage_paletted.cpp
  src/image_util/storeimage_paletted.cpp
)

set(ANGLE_TRANSLATOR_SOURCES
  src/compiler/translator/BaseTypes.cpp
  src/compiler/translator/BuiltInFunctionEmulator.cpp
  src/compiler/translator/CallDAG.cpp
  src/compiler/translator/CodeGen.cpp
  src/compiler/translator/CollectVariables.cpp
  src/compiler/translator/Compiler.cpp
  src/compiler/translator/ConstantUnion.cpp
  src/compiler/translator/Declarator.cpp
  src/compiler/translator/Diagnostics.cpp
  src/compiler/translator/DirectiveHandler.cpp
  src/compiler/translator/ExtensionBehavior.cpp
  src/compiler/translator/FlagStd140Structs.cpp
  src/compiler/translator/FunctionLookup.cpp
  src/compiler/translator/HashNames.cpp
  src/compiler/translator/ImmutableStringBuilder.cpp
  src/compiler/translator/ImmutableString_autogen.cpp
  src/compiler/translator/InfoSink.cpp
  src/compiler/translator/Initialize.cpp
  src/compiler/translator/IntermNode.cpp
  src/compiler/translator/IntermRebuild.cpp
  src/compiler/translator/IsASTDepthBelowLimit.cpp
  src/compiler/translator/Name.cpp
  src/compiler/translator/Operator.cpp
  src/compiler/translator/OutputTree.cpp
  src/compiler/translator/ParseContext.cpp
  src/compiler/translator/PoolAlloc.cpp
  src/compiler/translator/QualifierTypes.cpp
  src/compiler/translator/ShaderLang.cpp
  src/compiler/translator/ShaderVars.cpp
  src/compiler/translator/SizeClipCullDistance.cpp
  src/compiler/translator/Symbol.cpp
  src/compiler/translator/SymbolTable.cpp
  src/compiler/translator/SymbolTable_autogen.cpp
  src/compiler/translator/SymbolUniqueId.cpp
  src/compiler/translator/Types.cpp
  src/compiler/translator/ValidateAST.cpp
  src/compiler/translator/ValidateGlobalInitializer.cpp
  src/compiler/translator/ValidateVaryingLocations.cpp
  src/compiler/translator/VariablePacker.cpp
  src/compiler/translator/blocklayout.cpp
  src/compiler/translator/glslang_lex_autogen.cpp
  src/compiler/translator/glslang_tab_autogen.cpp
  src/compiler/translator/msl/AstHelpers.cpp
  src/compiler/translator/msl/ConstantNames.cpp
  src/compiler/translator/msl/DiscoverDependentFunctions.cpp
  src/compiler/translator/msl/DiscoverEnclosingFunctionTraverser.cpp
  src/compiler/translator/msl/DriverUniformMetal.cpp
  src/compiler/translator/msl/EmitMetal.cpp
  src/compiler/translator/msl/IdGen.cpp
  src/compiler/translator/msl/Layout.cpp
  src/compiler/translator/msl/MapFunctionsToDefinitions.cpp
  src/compiler/translator/msl/MapSymbols.cpp
  src/compiler/translator/msl/ModifyStruct.cpp
  src/compiler/translator/msl/Pipeline.cpp
  src/compiler/translator/msl/ProgramPrelude.cpp
  src/compiler/translator/msl/RewritePipelines.cpp
  src/compiler/translator/msl/SymbolEnv.cpp
  src/compiler/translator/msl/ToposortStructs.cpp
  src/compiler/translator/msl/TranslatorMSL.cpp
  src/compiler/translator/msl/UtilsMSL.cpp
  src/compiler/translator/tree_ops/AddDefaultReturnStatements.cpp
  src/compiler/translator/tree_ops/ClampFragDepth.cpp
  src/compiler/translator/tree_ops/ClampIndirectIndices.cpp
  src/compiler/translator/tree_ops/ClampPointSize.cpp
  src/compiler/translator/tree_ops/DeclareAndInitBuiltinsForInstancedMultiview.cpp
  src/compiler/translator/tree_ops/DeclarePerVertexBlocks.cpp
  src/compiler/translator/tree_ops/DeferGlobalInitializers.cpp
  src/compiler/translator/tree_ops/EmulateGLFragColorBroadcast.cpp
  src/compiler/translator/tree_ops/EmulateMultiDrawShaderBuiltins.cpp
  src/compiler/translator/tree_ops/EnsureLoopForwardProgress.cpp
  src/compiler/translator/tree_ops/ExpandFragmentOutputsToVec4.cpp
  src/compiler/translator/tree_ops/FoldConstantSwitch.cpp
  src/compiler/translator/tree_ops/FoldExpressions.cpp
  src/compiler/translator/tree_ops/GatherDefaultUniforms.cpp
  src/compiler/translator/tree_ops/InitializeVariables.cpp
  src/compiler/translator/tree_ops/MonomorphizeUnsupportedFunctions.cpp
  src/compiler/translator/tree_ops/PreTransformTextureCubeGradDerivatives.cpp
  src/compiler/translator/tree_ops/PruneEmptyCases.cpp
  src/compiler/translator/tree_ops/PruneNoOps.cpp
  src/compiler/translator/tree_ops/RecordConstantPrecision.cpp
  src/compiler/translator/tree_ops/ReduceInterfaceBlocks.cpp
  src/compiler/translator/tree_ops/RemoveArrayLengthMethod.cpp
  src/compiler/translator/tree_ops/RemoveAtomicCounterBuiltins.cpp
  src/compiler/translator/tree_ops/RemoveDynamicIndexing.cpp
  src/compiler/translator/tree_ops/RemoveInactiveInterfaceVariables.cpp
  src/compiler/translator/tree_ops/RemoveInvariantDeclaration.cpp
  src/compiler/translator/tree_ops/RemoveUnreferencedVariables.cpp
  src/compiler/translator/tree_ops/RemoveUnusedFramebufferFetch.cpp
  src/compiler/translator/tree_ops/RewriteArrayOfArrayOfOpaqueUniforms.cpp
  src/compiler/translator/tree_ops/RewriteAtomicCounters.cpp
  src/compiler/translator/tree_ops/RewriteDfdy.cpp
  src/compiler/translator/tree_ops/RewritePixelLocalStorage.cpp
  src/compiler/translator/tree_ops/RewriteStructSamplers.cpp
  src/compiler/translator/tree_ops/RewriteTexelFetchOffset.cpp
  src/compiler/translator/tree_ops/ScalarizeVecAndMatConstructorArgs.cpp
  src/compiler/translator/tree_ops/SeparateDeclarations.cpp
  src/compiler/translator/tree_ops/SimplifyLoopConditions.cpp
  src/compiler/translator/tree_ops/SplitSequenceOperator.cpp
  src/compiler/translator/tree_ops/UseGeneratedNamesForAnonymousStructs.cpp
  src/compiler/translator/tree_ops/msl/AddExplicitTypeCasts.cpp
  src/compiler/translator/tree_ops/msl/ConvertUnsupportedConstructorsToFunctionCalls.cpp
  src/compiler/translator/tree_ops/msl/FixTypeConstructors.cpp
  src/compiler/translator/tree_ops/msl/GuardFragDepthWrite.cpp
  src/compiler/translator/tree_ops/msl/HoistConstants.cpp
  src/compiler/translator/tree_ops/msl/IntroduceVertexIndexID.cpp
  src/compiler/translator/tree_ops/msl/RescopeGlobalVariables.cpp
  src/compiler/translator/tree_ops/msl/RewriteCaseDeclarations.cpp
  src/compiler/translator/tree_ops/msl/RewriteInterpolants.cpp
  src/compiler/translator/tree_ops/msl/RewriteOutArgs.cpp
  src/compiler/translator/tree_ops/msl/RewriteUnaddressableReferences.cpp
  src/compiler/translator/tree_ops/msl/SeparateCompoundExpressions.cpp
  src/compiler/translator/tree_ops/msl/TransposeRowMajorMatrices.cpp
  src/compiler/translator/tree_ops/msl/WrapMain.cpp
  src/compiler/translator/tree_util/DriverUniform.cpp
  src/compiler/translator/tree_util/FindFunction.cpp
  src/compiler/translator/tree_util/FindMain.cpp
  src/compiler/translator/tree_util/FindPreciseNodes.cpp
  src/compiler/translator/tree_util/FindSymbolNode.cpp
  src/compiler/translator/tree_util/IntermNodePatternMatcher.cpp
  src/compiler/translator/tree_util/IntermNode_util.cpp
  src/compiler/translator/tree_util/IntermTraverse.cpp
  src/compiler/translator/tree_util/ReplaceArrayOfMatrixVarying.cpp
  src/compiler/translator/tree_util/ReplaceClipCullDistanceVariable.cpp
  src/compiler/translator/tree_util/ReplaceShadowingVariables.cpp
  src/compiler/translator/tree_util/ReplaceVariable.cpp
  src/compiler/translator/tree_util/RewriteSampleMaskVariable.cpp
  src/compiler/translator/tree_util/RunAtTheBeginningOfShader.cpp
  src/compiler/translator/tree_util/RunAtTheEndOfShader.cpp
  src/compiler/translator/util.cpp
)

set(ANGLE_GPU_INFO_SOURCES
  src/gpu_info_util/SystemInfo.cpp
  src/gpu_info_util/SystemInfo_apple.mm
  src/gpu_info_util/SystemInfo_macos.mm
)

set(ANGLE_LIBANGLE_SOURCES
  src/libANGLE/AttributeMap.cpp
  src/libANGLE/BlobCache.cpp
  src/libANGLE/Buffer.cpp
  src/libANGLE/Caps.cpp
  src/libANGLE/Compiler.cpp
  src/libANGLE/Config.cpp
  src/libANGLE/Context.cpp
  src/libANGLE/ContextMutex.cpp
  src/libANGLE/Context_gles_1_0.cpp
  src/libANGLE/Debug.cpp
  src/libANGLE/Device.cpp
  src/libANGLE/Display.cpp
  src/libANGLE/EGLSync.cpp
  src/libANGLE/Error.cpp
  src/libANGLE/Fence.cpp
  src/libANGLE/Framebuffer.cpp
  src/libANGLE/FramebufferAttachment.cpp
  src/libANGLE/GLES1Renderer.cpp
  src/libANGLE/GLES1State.cpp
  src/libANGLE/GlobalMutex.cpp
  src/libANGLE/HandleAllocator.cpp
  src/libANGLE/Image.cpp
  src/libANGLE/ImageIndex.cpp
  src/libANGLE/IndexRangeCache.cpp
  src/libANGLE/LoggingAnnotator.cpp
  src/libANGLE/MemoryObject.cpp
  src/libANGLE/MemoryProgramCache.cpp
  src/libANGLE/MemoryShaderCache.cpp
  src/libANGLE/Observer.cpp
  src/libANGLE/PixelLocalStorage.cpp
  src/libANGLE/Platform.cpp
  src/libANGLE/Program.cpp
  src/libANGLE/ProgramExecutable.cpp
  src/libANGLE/ProgramLinkedResources.cpp
  src/libANGLE/ProgramPipeline.cpp
  src/libANGLE/Query.cpp
  src/libANGLE/Renderbuffer.cpp
  src/libANGLE/ResourceManager.cpp
  src/libANGLE/Sampler.cpp
  src/libANGLE/Semaphore.cpp
  src/libANGLE/Shader.cpp
  src/libANGLE/ShareGroup.cpp
  src/libANGLE/State.cpp
  src/libANGLE/Stream.cpp
  src/libANGLE/Surface.cpp
  src/libANGLE/Texture.cpp
  src/libANGLE/Thread.cpp
  src/libANGLE/TransformFeedback.cpp
  src/libANGLE/Uniform.cpp
  src/libANGLE/VaryingPacking.cpp
  src/libANGLE/VertexArray.cpp
  src/libANGLE/VertexAttribute.cpp
  src/libANGLE/angletypes.cpp
  src/libANGLE/capture/FrameCapture_mock.cpp
  src/libANGLE/capture/serialize_mock.cpp
  src/libANGLE/es3_copy_conversion_table_autogen.cpp
  src/libANGLE/format_map_autogen.cpp
  src/libANGLE/formatutils.cpp
  src/libANGLE/gles_extensions_autogen.cpp
  src/libANGLE/queryconversions.cpp
  src/libANGLE/queryutils.cpp
  src/libANGLE/renderer/BufferImpl.cpp
  src/libANGLE/renderer/ContextImpl.cpp
  src/libANGLE/renderer/DeviceImpl.cpp
  src/libANGLE/renderer/DisplayImpl.cpp
  src/libANGLE/renderer/EGLReusableSync.cpp
  src/libANGLE/renderer/EGLSyncImpl.cpp
  src/libANGLE/renderer/Format_table_autogen.cpp
  src/libANGLE/renderer/FramebufferImpl.cpp
  src/libANGLE/renderer/ImageImpl.cpp
  src/libANGLE/renderer/ProgramImpl.cpp
  src/libANGLE/renderer/ProgramPipelineImpl.cpp
  src/libANGLE/renderer/QueryImpl.cpp
  src/libANGLE/renderer/RenderbufferImpl.cpp
  src/libANGLE/renderer/ShaderImpl.cpp
  src/libANGLE/renderer/SurfaceImpl.cpp
  src/libANGLE/renderer/TextureImpl.cpp
  src/libANGLE/renderer/TransformFeedbackImpl.cpp
  src/libANGLE/renderer/VertexArrayImpl.cpp
  src/libANGLE/renderer/driver_utils.cpp
  src/libANGLE/renderer/driver_utils_mac.mm
  src/libANGLE/renderer/load_functions_table_autogen.cpp
  src/libANGLE/renderer/metal/BufferMtl.mm
  src/libANGLE/renderer/metal/CompilerMtl.mm
  src/libANGLE/renderer/metal/ContextMtl.mm
  src/libANGLE/renderer/metal/DeviceMtl.mm
  src/libANGLE/renderer/metal/DisplayMtl.mm
  src/libANGLE/renderer/metal/FrameBufferMtl.mm
  src/libANGLE/renderer/metal/IOSurfaceSurfaceMtl.mm
  src/libANGLE/renderer/metal/ImageMtl.mm
  src/libANGLE/renderer/metal/ProgramExecutableMtl.mm
  src/libANGLE/renderer/metal/ProgramMtl.mm
  src/libANGLE/renderer/metal/ProvokingVertexHelper.mm
  src/libANGLE/renderer/metal/QueryMtl.mm
  src/libANGLE/renderer/metal/RenderBufferMtl.mm
  src/libANGLE/renderer/metal/RenderTargetMtl.mm
  src/libANGLE/renderer/metal/SamplerMtl.mm
  src/libANGLE/renderer/metal/ShaderMtl.mm
  src/libANGLE/renderer/metal/SurfaceMtl.mm
  src/libANGLE/renderer/metal/SyncMtl.mm
  src/libANGLE/renderer/metal/TextureMtl.mm
  src/libANGLE/renderer/metal/TransformFeedbackMtl.mm
  src/libANGLE/renderer/metal/VertexArrayMtl.mm
  src/libANGLE/renderer/metal/blocklayoutMetal.cpp
  src/libANGLE/renderer/metal/mtl_buffer_manager.mm
  src/libANGLE/renderer/metal/mtl_buffer_pool.mm
  src/libANGLE/renderer/metal/mtl_command_buffer.mm
  src/libANGLE/renderer/metal/mtl_common.mm
  src/libANGLE/renderer/metal/mtl_context_device.mm
  src/libANGLE/renderer/metal/mtl_format_table_autogen.mm
  src/libANGLE/renderer/metal/mtl_format_utils.mm
  src/libANGLE/renderer/metal/mtl_library_cache.mm
  src/libANGLE/renderer/metal/mtl_msl_utils.mm
  src/libANGLE/renderer/metal/mtl_occlusion_query_pool.mm
  src/libANGLE/renderer/metal/mtl_pipeline_cache.mm
  src/libANGLE/renderer/metal/mtl_render_utils.mm
  src/libANGLE/renderer/metal/mtl_resources.mm
  src/libANGLE/renderer/metal/mtl_state_cache.mm
  src/libANGLE/renderer/metal/mtl_utils.mm
  src/libANGLE/renderer/metal/renderermtl_utils.cpp
  src/libANGLE/renderer/renderer_utils.cpp
  src/libANGLE/validationEGL.cpp
  src/libANGLE/validationES.cpp
  src/libANGLE/validationES1.cpp
  src/libANGLE/validationES2.cpp
  src/libANGLE/validationES3.cpp
  src/libANGLE/validationES31.cpp
  src/libANGLE/validationES32.cpp
  src/libANGLE/validationESEXT.cpp
)

set(ANGLE_GLESV2_SOURCES
  src/libGLESv2/egl_ext_stubs.cpp
  src/libGLESv2/egl_stubs.cpp
  src/libGLESv2/egl_stubs_getprocaddress_autogen.cpp
  src/libGLESv2/entry_points_egl_autogen.cpp
  src/libGLESv2/entry_points_egl_ext_autogen.cpp
  src/libGLESv2/entry_points_gles_1_0_autogen.cpp
  src/libGLESv2/entry_points_gles_2_0_autogen.cpp
  src/libGLESv2/entry_points_gles_3_0_autogen.cpp
  src/libGLESv2/entry_points_gles_3_1_autogen.cpp
  src/libGLESv2/entry_points_gles_3_2_autogen.cpp
  src/libGLESv2/entry_points_gles_ext_autogen.cpp
  src/libGLESv2/global_state.cpp
  src/libGLESv2/libGLESv2_autogen.cpp
)

set(ANGLE_EGL_SOURCES
  src/libEGL/egl_loader_autogen.cpp
  src/libEGL/libEGL_autogen.cpp
)
foreach(list ANGLE_COMMON_SOURCES ANGLE_TRANSLATOR_SOURCES ANGLE_GPU_INFO_SOURCES ANGLE_LIBANGLE_SOURCES ANGLE_GLESV2_SOURCES
             ANGLE_EGL_SOURCES)
  list(TRANSFORM ${list} PREPEND "${angle_SOURCE_DIR}/")
endforeach()

add_library(angle_common OBJECT ${ANGLE_COMMON_SOURCES})
add_library(angle_translator OBJECT ${ANGLE_TRANSLATOR_SOURCES})
add_library(angle_gpu_info OBJECT ${ANGLE_GPU_INFO_SOURCES})
add_library(angle_libangle OBJECT ${ANGLE_LIBANGLE_SOURCES} "${ANGLE_GEN}/compression_utils_portable.cc")
add_library(angle_glesv2 OBJECT ${ANGLE_GLESV2_SOURCES})
add_library(angle_egl OBJECT ${ANGLE_EGL_SOURCES})
set(ANGLE_TARGETS angle_common angle_translator angle_gpu_info angle_libangle angle_glesv2 angle_egl)

foreach(target IN LISTS ANGLE_TARGETS)
  set_target_properties(${target} PROPERTIES C_STANDARD 11 CXX_STANDARD 20 OBJCXX_STANDARD 20)
  target_include_directories(${target} PRIVATE "${angle_SOURCE_DIR}/include" "${angle_SOURCE_DIR}/src" "${ANGLE_GEN}"
    "${angle_SOURCE_DIR}/src/common/base" "${angle_SOURCE_DIR}/src/common/third_party/xxhash/src")
  target_compile_definitions(${target} PRIVATE NDEBUG ANGLE_ENABLE_CONTEXT_MUTEX=1 ANGLE_ENABLE_SHARE_CONTEXT_LOCK=1
    ANGLE_OUTSIDE_WEBKIT EGL_NO_X11)
  target_compile_options(${target} PRIVATE -O2 -fvisibility=hidden -fno-strict-aliasing -fno-strict-overflow -fno-math-errno
    -fno-delete-null-pointer-checks -Wno-nontrivial-memcall
    $<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-fno-exceptions -fno-rtti -fvisibility-inlines-hidden>)
endforeach()

foreach(target angle_translator angle_gpu_info angle_libangle angle_glesv2)
  target_compile_definitions(${target} PRIVATE ANGLE_ENABLE_METAL)
endforeach()

foreach(target angle_libangle angle_glesv2)
  target_compile_definitions(${target} PRIVATE LIBANGLE_IMPLEMENTATION ANGLE_PLATFORM_EXPORT= ANGLE_CAPTURE_ENABLED=0
    ANGLE_METAL_HAS_PREBUILT_INTERNAL_SHADERS)
endforeach()

foreach(target angle_glesv2 angle_egl)
  target_compile_definitions(${target} PRIVATE EGL_EGLEXT_PROTOTYPES EGL_EGL_PROTOTYPES=1 GL_GLES_PROTOTYPES=1 GL_GLEXT_PROTOTYPES)
endforeach()

target_compile_definitions(angle_glesv2 PRIVATE LIBGLESV2_IMPLEMENTATION
  "GL_API=__attribute__((visibility(\"default\")))" "GL_APICALL=__attribute__((visibility(\"default\")))")
target_compile_definitions(angle_egl PRIVATE LIBEGL_IMPLEMENTATION ANGLE_USE_EGL_LOADER
  ANGLE_DISPATCH_LIBRARY="libGLESv2" ANGLE_GLESV2_LIBRARY_NAME="libGLESv2" ANGLE_EGL_LIBRARY_NAME="libEGL"
  "EGLAPI=__attribute__((visibility(\"default\")))")

set_source_files_properties("${angle_SOURCE_DIR}/src/libANGLE/renderer/metal/DisplayMtl.mm" PROPERTIES
  OBJECT_DEPENDS "${ANGLE_GEN}/mtl_internal_shaders.metallib" COMPILE_OPTIONS -Wno-c23-extensions)

# libGLESv2 is angle; libEGL finds it beside itself when the first egl call comes
add_library(GLESv2 SHARED $<TARGET_OBJECTS:angle_common> $<TARGET_OBJECTS:angle_translator> $<TARGET_OBJECTS:angle_gpu_info>
  $<TARGET_OBJECTS:angle_libangle> $<TARGET_OBJECTS:angle_glesv2>)
target_link_libraries(GLESv2 PRIVATE z "-framework Cocoa" "-framework CoreGraphics" "-framework IOKit" "-framework IOSurface"
  "-framework Metal" "-framework QuartzCore")

add_library(EGL SHARED $<TARGET_OBJECTS:angle_common> $<TARGET_OBJECTS:angle_egl>)
target_link_libraries(EGL PRIVATE "-framework CoreFoundation" "-framework Foundation" "-framework Metal")

foreach(target GLESv2 EGL)
  target_link_options(${target} PRIVATE -Wl,-dead_strip)
  set_target_properties(${target} PROPERTIES INSTALL_NAME_DIR "@rpath" BUILD_WITH_INSTALL_NAME_DIR ON)
endforeach()
