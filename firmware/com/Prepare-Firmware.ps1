param(
    [Parameter(Mandatory)][string]$ControlSource,
    [string]$Destination = (Join-Path $PSScriptRoot '../../build/control-com-v3-source')
)

$ErrorActionPreference = 'Stop'
$src = (Resolve-Path -LiteralPath $ControlSource).Path
$dst = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
if ((Test-Path -LiteralPath $dst) -or
    $dst.StartsWith($src.TrimEnd('\', '/') + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw "Select a new staging directory outside the original control project: $dst"
}

function Replace-Once([string]$Content, [string]$Needle, [string]$Replacement) {
    if ([regex]::Matches($Content, [regex]::Escape($Needle)).Count -ne 1) {
        throw "Unexpected control source layout: $Needle"
    }
    $Content.Replace($Needle, $Replacement)
}

$main = Get-Content -Raw -LiteralPath "$src/Core/Src/main.c"
$main = Replace-Once $main '#include "control_demo.h"' "#include `"control_demo.h`"`n#include `"control_com.h`""
$main = Replace-Once $main '  Control_Init();' "  Control_Init();`n  ControlCom_Init();"
$main = Replace-Once $main '    Control_Task();' '    ControlCom_Task(HAL_GetTick());'

$cmake = Get-Content -Raw -LiteralPath "$src/CMakeLists.txt"
$cmake = Replace-Once $cmake 'set(CMAKE_PROJECT_NAME Control)' 'set(CMAKE_PROJECT_NAME ControlCom)'
$cmake = Replace-Once $cmake 'project(${CMAKE_PROJECT_NAME})' 'project(${CMAKE_PROJECT_NAME} LANGUAGES C ASM)'
$comBuild = @'
target_link_libraries(${CMAKE_PROJECT_NAME} stm32cubemx)

option(OMNINAV_COM_STANDALONE "Use the transport snapshot inside this staged copy" OFF)
if(OMNINAV_COM_STANDALONE)
    set(com_src "${CMAKE_CURRENT_SOURCE_DIR}/Core/Src")
    set(com_inc "${CMAKE_CURRENT_SOURCE_DIR}/Core/Inc")
else()
    set(OMNINAV_COM_SOURCE_DIR [==[@TRANSPORT@]==] CACHE PATH "Reviewed OmniNav COM transport source")
    set(com_src "${OMNINAV_COM_SOURCE_DIR}")
    set(com_inc "${OMNINAV_COM_SOURCE_DIR}")
    if(NOT EXISTS "${com_src}/control_com.c")
        message(FATAL_ERROR "Set OMNINAV_COM_SOURCE_DIR to firmware/com, or explicitly select OMNINAV_COM_STANDALONE")
    endif()
endif()
target_sources(${CMAKE_PROJECT_NAME} PRIVATE "${com_src}/control_com.c" "${com_src}/control_com_uart.c")
target_include_directories(${CMAKE_PROJECT_NAME} BEFORE PRIVATE "${com_inc}")
set(OMNINAV_COM_UART "" CACHE STRING "Explicit pin map: 3 = PB10/PB11, 1 = remapped PB6/PB7")
if(NOT OMNINAV_COM_UART MATCHES "^[13]$")
    message(FATAL_ERROR "Confirm the board wiring then set OMNINAV_COM_UART to 3 or 1")
endif()
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE OMNINAV_COM_UART=${OMNINAV_COM_UART})
'@
$cmake = Replace-Once $cmake 'target_link_libraries(${CMAKE_PROJECT_NAME} stm32cubemx)' ($comBuild.Replace('@TRANSPORT@', $PSScriptRoot.Replace('\', '/')))

New-Item -ItemType Directory -Path $dst | Out-Null
foreach ($item in 'Core','Drivers','cmake','startup_stm32f103xb.s','STM32F103xx_FLASH.ld') {
    Copy-Item -LiteralPath (Join-Path $src $item) -Destination $dst -Recurse
}
Copy-Item -LiteralPath "$PSScriptRoot/control_com.c","$PSScriptRoot/control_com_uart.c" -Destination "$dst/Core/Src/"
Copy-Item -LiteralPath "$PSScriptRoot/control_com.h","$PSScriptRoot/control_com_wire.h" -Destination "$dst/Core/Inc/"
Set-Content -LiteralPath "$dst/Core/Src/main.c" -Value $main -Encoding ascii
[IO.File]::WriteAllText("$dst/CMakeLists.txt", $cmake, [Text.UTF8Encoding]::new($false))
Write-Output $dst
