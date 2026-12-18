# Loudness (tone compensation): low shelf 180 Hz + high shelf 6 kHz, the boost follows
# the UI volume. agc.c: auto volume (station level riding). Filters run on esp-dsp biquads (S3 SIMD build: dsps_biquad_f32_aes3).
idf_component_register(
    SRCS "loudness.c" "agc.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES espressif__esp-dsp
)
