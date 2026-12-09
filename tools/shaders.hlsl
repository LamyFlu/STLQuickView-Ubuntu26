// Direct3D 11 shaders for STL Quick View, compiled by build.cmd with fxc (shader model 4.0, so
// feature level 10_0 hardware works too). The lighting reproduces the OpenGL fallback's
// fixed-function rig per pixel: ambient + key light with a soft highlight + dim fill light.

cbuffer Frame : register(b0) {
    row_major float4x4 transform;   // model -> clip
    row_major float4x4 rotation;    // model -> eye, for normals
    row_major float4x4 modelView;   // model -> eye position (camera at the origin)
    float4 material;                // model colour
    float4 keyDirection;            // xyz, eye space, normalised; w = key diffuse
    float4 fillDirection;           // xyz, eye space, normalised
    float4 fillColor;               // rgb fill diffuse
    float4 terms;                   // x = ambient, y = key specular, z = shininess, w = perspective
};

struct MeshIn { float3 position : POSITION; float3 normal : NORMAL; float4 color : COLOR; };
struct MeshOut {
    float4 position : SV_Position;
    float3 normal : NORMAL;
    float3 color : COLOR;
    float3 eye : TEXCOORD0;   // eye-space position
};

MeshOut MeshVS(MeshIn input) {
    MeshOut output;
    output.position = mul(float4(input.position, 1), transform);
    output.normal = mul(float4(input.normal, 0), rotation).xyz;
    output.color = lerp(material.rgb, input.color.rgb, input.color.a);
    output.eye = mul(float4(input.position, 1), modelView).xyz;
    return output;
}

float4 MeshPS(MeshOut input) : SV_Target {
    float3 n = normalize(input.normal);
    // Direction to the viewer: toward the camera in perspective, straight out of the screen in
    // orthographic.
    const float3 toViewer = terms.w > 0 ? normalize(-input.eye) : float3(0, 0, 1);
    if (dot(n, toViewer) < 0) n = -n;   // two-sided lighting: light the side facing the viewer
    const float3 base = input.color;
    const float key = dot(n, keyDirection.xyz);
    float3 color = terms.x * base;
    color += keyDirection.w * base * saturate(key);
    color += fillColor.rgb * base * saturate(dot(n, fillDirection.xyz));
    if (key > 0) {
        const float3 halfway = normalize(keyDirection.xyz + toViewer);
        color += terms.y * pow(saturate(dot(n, halfway)), terms.z);
    }
    // Dark surfaces: a soft rim where they turn away from the viewer, so edges and silhouettes
    // read against a dark background. Fades out for mid-tone and lighter colours.
    const float darkness = saturate((0.32 - dot(base, float3(0.299, 0.587, 0.114))) / 0.32);
    color += darkness * 0.22 * pow(1 - saturate(dot(n, toViewer)), 2) * float3(0.85, 0.9, 1);
    return float4(saturate(color), 1);
}

struct ColorIn { float3 position : POSITION; float4 color : COLOR; };
struct ColorOut { float4 position : SV_Position; float4 color : COLOR; };

ColorOut ColorVS(ColorIn input) {
    ColorOut output;
    output.position = mul(float4(input.position, 1), transform);
    output.color = input.color;
    return output;
}

float4 ColorPS(ColorOut input) : SV_Target { return input.color; }
