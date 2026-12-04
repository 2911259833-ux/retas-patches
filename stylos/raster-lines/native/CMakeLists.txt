cmake_minimum_required(VERSION 3.25)
project(StylosPolyvectorFlow LANGUAGES CXX)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Windows x64 required")
endif()
set(POLYVECTOR_SOURCE "" CACHE PATH "Root containing vendor/pvflow and native/compat")
if(NOT POLYVECTOR_SOURCE)
  include(FetchContent)
  FetchContent_Declare(polyvector URL https://files.pythonhosted.org/packages/80/b3/2ed56ede28a8ace765ffb97760c1f46f28f879ea2ef673ea4de325fdda42/polyvec-0.1.0.tar.gz
    SOURCE_SUBDIR native-only-sources URL_HASH SHA256=678681788a5d2bf8b3221ff98ac187b76037abb909f9b169fdf00b7cca0d9dad)
  FetchContent_MakeAvailable(polyvector)
  set(POLYVECTOR_SOURCE "${polyvector_SOURCE_DIR}/src/polyvec")
endif()
set(pv "${POLYVECTOR_SOURCE}/vendor/pvflow")
set(compat "${POLYVECTOR_SOURCE}/native/compat")
find_path(EIGEN_HEADERS Eigen/Dense PATH_SUFFIXES eigen3 REQUIRED)
find_path(BOOST_HEADERS boost/graph/adjacency_list.hpp REQUIRED)
if(OPENCV_KERNEL_DIR)
  # The upstream static package also exports codecs excluded by BUILD_LIST.
  # Link only the three installed kernel archives required by this worker.
  set(OpenCV_INCLUDE_DIRS "${OPENCV_KERNEL_DIR}/include")
  set(kernels "${OPENCV_KERNEL_DIR}/x64/mingw/staticlib")
  foreach(name IN ITEMS opencv_imgproc4120 opencv_core4120 zlib)
    find_library(kernel_${name} NAMES ${name} PATHS "${kernels}" NO_DEFAULT_PATH REQUIRED)
    list(APPEND OpenCV_LIBS "${kernel_${name}}")
  endforeach()
  list(APPEND OpenCV_LIBS pthread)
else()
  find_package(OpenCV 4 CONFIG REQUIRED COMPONENTS core imgproc)
endif()
set(OPENCV_CODEC_HEADERS "" CACHE PATH "OpenCV imgcodecs public headers for the headless upstream declarations")
find_path(HIGHS_HEADERS Highs.h PATH_SUFFIXES highs REQUIRED)
find_path(NCNN_HEADERS c_api.h PATH_SUFFIXES ncnn REQUIRED)
foreach(lib IN ITEMS highs ncnn)
  find_library(${lib}_path NAMES ${lib} REQUIRED)
endforeach()
file(GLOB algorithm "${pv}/src/*.cpp")
list(FILTER algorithm EXCLUDE REGEX "/(main|mainwindow|imagequiverviewer|MyScrollArea|chopThisCurve|GraphToTracing|OrientRoots|ExportSVG|distanceGraph|FrameFieldFlow|TopologyOptimizer|Coverage)\\.cpp$")
file(READ "${pv}/src/main.cpp" flow_main)
string(FIND "${flow_main}" "int main(int argc" entry)
if(entry LESS 1)
  message(FATAL_ERROR "Unsupported PolyVector Flow entry point")
endif()
string(SUBSTRING "${flow_main}" 0 ${entry} flow_helpers)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/flow_helpers.inc" "${flow_helpers}")
include_directories("${CMAKE_CURRENT_BINARY_DIR}")
# Keep upstream's energies, field derivatives, resampling and topology. The
# headless worker only needs the last curve from the smoothing trajectory.
file(READ "${pv}/src/FrameFieldFlow.cpp" field_source)
string(FIND "${field_source}" "std::vector<MyPolyline> FrameFieldFlow::flow(" begin_flow)
string(FIND "${field_source}" "FrameFieldFlow::FrameFieldFlow(" end_flow)
if(begin_flow LESS 1 OR end_flow LESS_EQUAL begin_flow)
  message(FATAL_ERROR "Unsupported PolyVector Flow smoothing implementation")
endif()
string(SUBSTRING "${field_source}" 0 ${begin_flow} field_prefix)
string(SUBSTRING "${field_source}" ${end_flow} -1 field_methods)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/field_methods.inc"
     CONTENT "@field_prefix@\n@field_methods@" @ONLY)
file(READ "${pv}/src/TopologyOptimizer.cpp" topology_source)
set(reference_query "computeActivePointsPerComponent(reebGraph, pts, origMask, nComponents, vertexToComponent, allRoots, false, false)")
string(FIND "${topology_source}" "${reference_query}" active_query)
if(active_query LESS 0)
  message(FATAL_ERROR "Unsupported PolyVector Flow point assignment")
endif()
string(REPLACE "${reference_query}"
  "nearby_active_points(reebGraph, pts, origMask, nComponents, vertexToComponent, allRoots)"
  topology_source "${topology_source}")
# Temporary shortest-path roots have no archived cluster ID. Predecessor
# and distance arrays are sized and read by the graph's dense descriptors.
string(REPLACE "get(&Cluster::clusterIdx," "get(boost::vertex_index,"
       topology_source "${topology_source}")
string(REPLACE "do { // process each component in the queue"
       "while (!componentsToProcess.empty()) {" topology_source "${topology_source}")
string(REPLACE "} while (!componentsToProcess.empty());" "}"
       topology_source "${topology_source}")
# A junction search consumes a chain endpoint before removing that chain.
foreach(endpoint IN ITEMS first second)
  string(REPLACE
    "basicChains.erase(basicChains.begin() + i);\n                needToCover.erase(basicChains[i].${endpoint});"
    "needToCover.erase(basicChains[i].${endpoint});\n                basicChains.erase(basicChains.begin() + i);"
    topology_source "${topology_source}")
endforeach()
string(REPLACE "}\n/**\n * This function finds the labeled point id"
               "    return false;\n}\n/**\n * This function finds the labeled point id"
               topology_source "${topology_source}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/topology_optimized.cpp"
  CONTENT "#include \"stdafx.h\"\n#include \"${CMAKE_CURRENT_SOURCE_DIR}/components.h\"\n@topology_source@" @ONLY)
file(READ "${pv}/src/Coverage.cpp" coverage_source)
# Width disks around border strokes may reach outside the padded raster.
string(REPLACE "mask.at<uchar>(i, j) != 0"
  "i >= 0 && i < mask.rows && j >= 0 && j < mask.cols && mask.at<uchar>(i, j) != 0"
  coverage_source "${coverage_source}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/coverage_clipped.cpp" CONTENT "@coverage_source@" @ONLY)
add_executable(StylosPolyvectorFlow64 "${CMAKE_CURRENT_BINARY_DIR}/topology_optimized.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/coverage_clipped.cpp"
    main.cpp bitmap.cpp flow.cpp smoothing.cpp components.cpp distances.cpp ${algorithm} "${compat}/gurobi/gurobi_shim.cpp")
target_compile_features(StylosPolyvectorFlow64 PRIVATE cxx_std_17)
target_compile_definitions(StylosPolyvectorFlow64 PRIVATE NDEBUG NOMINMAX _USE_MATH_DEFINES)
target_include_directories(StylosPolyvectorFlow64 BEFORE PRIVATE "${compat}/headless" "${compat}/gurobi"
    "${pv}/src" "${pv}" "${POLYVECTOR_SOURCE}/vendor/paal" "${EIGEN_HEADERS}" "${BOOST_HEADERS}"
    ${OpenCV_INCLUDE_DIRS} "${OPENCV_CODEC_HEADERS}" "${HIGHS_HEADERS}" "${NCNN_HEADERS}")
target_link_libraries(StylosPolyvectorFlow64 PRIVATE ${OpenCV_LIBS} "${highs_path}" "${ncnn_path}")
if(MSVC)
  target_compile_options(StylosPolyvectorFlow64 PRIVATE /bigobj /utf-8 /FIiso646.h /Gy)
  target_link_options(StylosPolyvectorFlow64 PRIVATE /OPT:REF)
else()
  target_compile_options(StylosPolyvectorFlow64 PRIVATE -O1 -Wa,-mbig-obj -ffunction-sections -fdata-sections -Wno-narrowing)
  set_source_files_properties(smoothing.cpp PROPERTIES COMPILE_OPTIONS "-O2;-fno-math-errno")
  target_link_options(StylosPolyvectorFlow64 PRIVATE -municode -Wl,--gc-sections -s)
endif()
add_executable(StylosFastLines64 fast.cpp fast_mask.cpp bitmap.cpp)
add_executable(benchmark_thinning EXCLUDE_FROM_ALL ../../../tests/plugins/benchmark_thinning.cpp fast_mask.cpp bitmap.cpp)
find_package(OpenMP)
foreach(target IN ITEMS StylosFastLines64 benchmark_thinning)
  target_compile_features(${target} PRIVATE cxx_std_17)
  target_compile_definitions(${target} PRIVATE NOMINMAX)
  target_include_directories(${target} PRIVATE "${EIGEN_HEADERS}" ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(${target} PRIVATE ${OpenCV_LIBS})
  if(OpenMP_CXX_FOUND)
    target_link_libraries(${target} PRIVATE OpenMP::OpenMP_CXX)
  endif()
  if(NOT MSVC)
    target_link_options(${target} PRIVATE -municode -Wl,--gc-sections -s)
  endif()
endforeach()
if(OpenMP_CXX_FOUND)
 target_link_libraries(StylosPolyvectorFlow64 PRIVATE OpenMP::OpenMP_CXX)
else()
 target_include_directories(StylosPolyvectorFlow64 PRIVATE "${compat}/noomp")
endif()
