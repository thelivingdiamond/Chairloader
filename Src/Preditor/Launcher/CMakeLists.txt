set(SOURCE_FILES
	CMakeLists.txt

	Resources/Preditor.rc

	ConfigValidationStage.cpp
	ConfigValidationStage.h
	ExtractionOptions.h
	ExtractionStage.cpp
	ExtractionStage.h
	LoadGameStage.cpp
	LoadGameStage.h
	MainStage.cpp
	MainStage.h
	PreditorApp.cpp
	PreditorApp.h
	ProjectCreateStage.cpp
	ProjectCreateStage.h
	ProjectSelectStage.cpp
	ProjectSelectStage.h
)

add_executable(Preditor.Launcher WIN32
	${SOURCE_FILES}
)

target_include_directories(Preditor.Launcher PRIVATE
	.
)

target_link_libraries(Preditor.Launcher
	Preditor.Assets
	Preditor.Common
	Preditor.EditTools
	Preditor.Engine
	Preditor.FlowgraphEditor
	Preditor.GameEditor
	Preditor.Input
	Preditor.LevelEditor
	Preditor.Main
	Preditor.ReferenceCatalog
	Preditor.Viewport
	D3D11.lib
	libzip::zip
	libzippp::libzippp
)

if(PREY_MOONCRASH)
	set_target_properties(Preditor.Launcher PROPERTIES OUTPUT_NAME "PreditorMooncrash")
	cl_output_to_data(Preditor.Launcher)
	cl_version_info(Preditor.Launcher "PreditorMooncrash.exe" "Preditor Mooncrash")
else()
	set_target_properties(Preditor.Launcher PROPERTIES OUTPUT_NAME "Preditor")
	cl_output_to_data(Preditor.Launcher)
	cl_version_info(Preditor.Launcher "Preditor.exe" "Preditor")
endif()

source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${SOURCE_FILES})
