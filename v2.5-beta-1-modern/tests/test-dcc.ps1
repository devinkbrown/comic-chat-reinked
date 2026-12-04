# Run the DCC loopback regression through the classic network test runner.
& (Join-Path $PSScriptRoot 'test-classic-network.ps1') -TestName dcc-loopback
