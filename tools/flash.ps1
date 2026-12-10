# Flash GasGuard from Windows.
# Requires avrdude for Windows (e.g. https://github.com/avrdudes/avrdude/releases)
# Usage: .\tools\flash.ps1 -Port COM3 [-Hex build\avr\gasguard.hex] [-Bench]
# The simulation image (make avr-sim, gasguard_sim.hex) replaces the MQ-5 sensor by a
# potentiometer (FMEA F41). The bench image (make avr-bench, gasguard_bench.hex) accepts
# commands that hang the loop or force overruns (FMEA F49). The RECAL image (make avr-recal,
# gasguard_recal.hex) has a default MQ-5 zero of 135 raw. All three are refused unless
# -Bench is given, for a bench test only.
param(
    [Parameter(Mandatory = $true)][string]$Port,
    [string]$Hex = "build\avr\gasguard.hex",
    [switch]$Bench
)
if (-not (Test-Path $Hex)) {
    Write-Error "HEX file not found: $Hex. Run 'make avr' in WSL first."
    exit 1
}
if ((Split-Path $Hex -Leaf) -match 'sim|bench|recal' -and -not $Bench) {
    Write-Error "Bench image refused: $Hex is for bench tests only (FMEA F41, F49). Add -Bench for a bench test only."
    exit 1
}
# Arduino Uno R3: optiboot bootloader, 115200 baud
avrdude -p atmega328p -c arduino -P $Port -b 115200 -U "flash:w:${Hex}:i"
exit $LASTEXITCODE
