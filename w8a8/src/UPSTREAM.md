The C inference engine, host kernels, ESP32-S3 PIE kernels and calibration
reference are adapted from [tiny-voca-esp32s3](https://github.com/ngxson/tiny-voca-esp32s3/tree/21e5ee726a36c9e3d5a61a0a105642ec1f49292a)
by ngxson, including work by ViezeVingertjes on kernel speed and acoustic
streaming. See the included [Apache License 2.0](LICENSE) for the upstream code.

SurdAI adapted the model format, bilingual token handling, residual layers,
quantization, synthesis scheduling and host and device kernels for SPX TTS Mini.
