cmake_minimum_required(VERSION 3.16)
project(FactorySpawnerProductionSolverTests LANGUAGES CXX)

enable_testing()
set(solver_dir "${CMAKE_CURRENT_LIST_DIR}/../../Source/FactorySpawner/Private/Production")
add_executable(production_solver_tests ProductionSolverTest.cpp "${solver_dir}/ProductionSolver.cpp")
target_include_directories(production_solver_tests PRIVATE "${solver_dir}")
target_compile_features(production_solver_tests PRIVATE cxx_std_20)
add_test(NAME ProductionSolver COMMAND production_solver_tests)
