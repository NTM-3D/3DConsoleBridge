#pragma once

// The values of Config below.
struct ShaderConfig {
  int inputLayout;
  int outputMode;
  int swapEyes;
  int showOverlay;
  float trimAbove;
  float trimBelow;
  float pictureScale[2];
  float sourceRect[4];
  float nextShare;
  float overlayShift;
  float overlayScale[2];
  float lowerShift;
  int bt601;
  float unused[2];
};
static_assert(sizeof(ShaderConfig) % 16 == 0);

// Everything is one full-screen triangle. PSMain takes the captured frame in any
// input layout and writes it in any output layout. PSAnalysis makes the small
// greyscale copy that StereoDetector looks at.
static const char *const kShaderCode = R"(
Texture2D InputTexture   : register(t0);
Texture2D OverlayTexture : register(t1);
Texture2D NextTexture    : register(t2);
SamplerState Linear      : register(s0);

cbuffer Config : register(b0) {
    int   InputLayout;   // StereoLayout: 0 2D, 1 frame packing, 2 half SBS, 3 half TAB
    int   OutputMode;    // 0 SBS, 1 TAB, 2 rows, 3 columns, 4 checkerboard, 5 anaglyph, 6 2D
    int   SwapEyes;
    int   ShowOverlay;
    float TrimAbove;     // lines above and below the frame-packing band that it is mixed into
    float TrimBelow;
    float2 PictureScale; // share of the eye's area the picture fills, the rest stays black
    float4 SourceRect;   // the picture inside the captured frame, in pixels: x, y, width, height
    float NextShare;     // how much of this refresh belongs to the next frame already
    float OverlayShift;  // how far each eye's overlay moves inwards, which brings it forward
    float2 OverlayScale; // share of the eye's area that the overlay fills
    float LowerShift;    // how many lines the lower eye of frame packing sits too low
    int   Bt601;         // the frame was decoded as BT.709, but it is BT.601
    float2 Unused;
};

struct PSInput { float4 position : SV_Position; float2 uv : TEXCOORD0; };

PSInput VSMain(uint id : SV_VertexID) {
    PSInput o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.position = float4(o.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return o;
}

// A colour of the captured frame. Undoes BT.709 and then does BT.601.
float3 Captured(Texture2D frame, float2 at) {
    float3 color = frame.SampleLevel(Linear, at, 0).rgb;
    if (Bt601)
        color = saturate(float3(dot(color, float3( 0.91360f, 0.07848f,  0.00792f)),
                                dot(color, float3(-0.10504f, 1.17217f, -0.06713f)),
                                dot(color, float3( 0.00958f, 0.03222f,  0.95820f))));
    return color;
}

float3 SampleFrame(int eye, float2 uv) {
    uv = (uv - 0.5f) / PictureScale + 0.5f;
    if (any(uv < 0.0f) || any(uv > 1.0f))
        return 0.0f;

    float2 size;
    InputTexture.GetDimensions(size.x, size.y);

    // The rectangle of this eye inside the source, in pixels.
    float2 origin = float2(0.0f, 0.0f);
    float2 extent = SourceRect.zw;
    float2 lowest = 0.5f, highest = -0.5f; // half a pixel, so filtering never reaches the other eye
    int source = SwapEyes ? 1 - eye : eye;
    if (InputLayout == 1) {
        // 1080+45+1080 and 720+30+720 lines are both 24:1:24, at any scale.
        extent.y = SourceRect.w * 24.0f / 49.0f;
        origin.y = source ? SourceRect.w * 25.0f / 49.0f : 0.0f;
        if (source) {
            // The lines at the end that it moves onto are the card's own black ones.
            origin.y += LowerShift;
            lowest.y += TrimBelow;
            highest.y -= 2.0f * LowerShift;
        } else {
            highest.y -= TrimAbove;
        }
    } else if (InputLayout == 2) {
        extent.x = SourceRect.z * 0.5f;
        origin.x = source ? extent.x : 0.0f;
    } else if (InputLayout == 3) {
        extent.y = SourceRect.w * 0.5f;
        origin.y = source ? extent.y : 0.0f;
    }
    float2 p = SourceRect.xy + origin + clamp(uv * extent, lowest, extent + highest);
    float3 color = Captured(InputTexture, p / size);
    if (NextShare > 0.0f) {
        // Mixed as light, which is what the eye adds up. A gamma of 2 is close enough.
        float3 next = Captured(NextTexture, p / size);
        color = sqrt(lerp(color * color, next * next, NextShare));
    }

    return color;
}

// The overlay keeps its own shape and place, whatever shape the frame below it has.
float3 SampleEye(int eye, float2 uv) {
    float3 color = SampleFrame(eye, uv);
    if (ShowOverlay) {
        uv = (uv - 0.5f) / OverlayScale + 0.5f;
        uv.x += (SwapEyes ? 1 - eye : eye) ? OverlayShift : -OverlayShift;
        float4 overlay = OverlayTexture.SampleLevel(Linear, uv, 0);
        color = lerp(color, overlay.rgb, overlay.a);
    }
    return color;
}

// Dubois least-squares matrices for red/cyan glasses.
float3 Anaglyph(float3 l, float3 r) {
    return saturate(float3(
        dot(l, float3( 0.437f,  0.449f,  0.164f)) + dot(r, float3(-0.011f, -0.032f, -0.007f)),
        dot(l, float3(-0.062f, -0.062f, -0.024f)) + dot(r, float3( 0.377f,  0.761f,  0.009f)),
        dot(l, float3(-0.048f, -0.050f, -0.017f)) + dot(r, float3(-0.026f, -0.093f,  1.234f))));
}

float4 PSMain(PSInput input) : SV_Target {
    float2 uv = input.uv;
    int2 pixel = int2(input.position.xy);
    int eye = 0;

    if (OutputMode == 0) {
        eye = uv.x >= 0.5f;
        uv.x = uv.x * 2.0f - eye;
    } else if (OutputMode == 1) {
        eye = uv.y >= 0.5f;
        uv.y = uv.y * 2.0f - eye;
    } else if (OutputMode == 2) {
        eye = pixel.y & 1;
    } else if (OutputMode == 3) {
        eye = pixel.x & 1;
    } else if (OutputMode == 4) {
        eye = (pixel.x + pixel.y) & 1;
    } else if (OutputMode == 5) {
        float3 l = SampleEye(0, uv), r = SampleEye(1, uv);
        // 2D keeps its colours, only the overlay in front of it differs between the eyes.
        return float4(InputLayout == 0 && all(l == r) ? l : Anaglyph(l, r), 1.0f);
    }
    return float4(SampleEye(eye, uv), 1.0f);
}

float4 PSAnalysis(PSInput input) : SV_Target {
    // 4x4 filtered taps spread over the source area of this output pixel.
    float2 dx = ddx(input.uv), dy = ddy(input.uv);
    float sum = 0.0f;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            float2 uv = input.uv + dx * ((x - 1.5f) * 0.25f) + dy * ((y - 1.5f) * 0.25f);
            sum += dot(InputTexture.SampleLevel(Linear, uv, 0).rgb,
                       float3(0.2126f, 0.7152f, 0.0722f));
        }
    return sum / 16.0f;
}
)";

// Added to the above for recording. A video encoder takes the brightness in full size and the
// colour in half of it, both as BT.709 in the limited range.
static const char *const kRecordShaderCode = R"(
float Luma(float3 c) { return dot(c, float3(0.2126f, 0.7152f, 0.0722f)); }

float PSLuma(PSInput input) : SV_Target {
    return (16.0f + 219.0f * Luma(PSMain(input).rgb)) / 255.0f;
}

float2 PSChroma(PSInput input) : SV_Target {
    float3 c = PSMain(input).rgb;
    float y = Luma(c);
    return (128.0f + 224.0f * float2((c.b - y) / 1.8556f, (c.r - y) / 1.5748f)) / 255.0f;
}
)";
