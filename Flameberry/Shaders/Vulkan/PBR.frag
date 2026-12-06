#version 450

layout(location = 0) in vec3 v_WorldSpacePosition;
layout(location = 1) in vec3 v_Normal;
layout(location = 2) in vec2 v_TextureCoords;
layout(location = 3) in vec3 v_ViewSpacePosition;
layout(location = 4) in mat3 v_TBNMatrix;

layout(location = 0) out vec4 o_FragColor;

#define PI 3.1415926535897932384626433832795
#define CASCADE_COUNT 4

#define POISSON_PROVIDE_32_SAMPLES
#include "Include/poisson.glsl"

#include "Include/CubemapCommon.glsl"
#include "Include/HDRCommon.glsl"

struct DirectionalLight {
    vec3  Direction;
    vec3  Color;
    float Intensity, LightSize;
};

struct PointLight {
    vec3  Position;
    vec3  Color;
    float Intensity;
};

struct SpotLight {
    vec3  Position;
    vec3  Direction;
    vec3  Color;
    float Intensity;
    float InnerConeAngle;
    float OuterConeAngle;
};

struct SceneRendererSettingsUniform {
    int EnableShadows, ShowCascades, SoftShadows, SkyReflections;
    float GammaCorrectionFactor, Exposure;
};

// These are the uniforms that are set by Renderer and are not exposed to the Material class
// How do we decide that? The classes which are marked by _FBY_ prefix are considered Renderer only
layout(std140, set = 1, binding = 0) uniform _FBY_SceneData {
    mat4 CascadeMatrices[CASCADE_COUNT];
    vec4 CascadeDepthSplits;
    vec3 CameraPosition;
    DirectionalLight DirectionalLight;
    PointLight PointLights[10];
    SpotLight SpotLights[10];
    int PointLightCount, SpotLightCount;
    float SkyLightIntensity;
    SceneRendererSettingsUniform SceneRendererSettings;
} u_SceneData;

// These are the uniforms that are set by Renderer and are not exposed to the Material class
// How do we decide that? The classes which are marked by _FBY_ prefix are considered Renderer only
layout(set = 2, binding = 0) uniform sampler2DArray _FBY_u_ShadowMapSamplerArray;

// These are the uniforms that are set by Renderer and are not exposed to the Material class
// How do we decide that? The classes which are marked by _FBY_ prefix are considered Renderer only
layout(set = 3, binding = 0) uniform samplerCube _FBY_u_Skymap;
layout(set = 3, binding = 1) uniform samplerCube _FBY_u_IrradianceMap;
layout(set = 3, binding = 2) uniform samplerCube _FBY_u_PrefilteredMap;
layout(set = 3, binding = 3) uniform sampler2D   _FBY_u_BRDFLUTMap;

// These are the uniforms that are exposed to the Material class
// How do we decide that? The classes which are not marked by _FBY_ prefix are exposed to the Material class
layout(set = 4, binding = 0) uniform sampler2D u_AlbedoMapSampler;
layout(set = 4, binding = 1) uniform sampler2D u_NormalMapSampler;
layout(set = 4, binding = 2) uniform sampler2D u_RoughnessMapSampler;
layout(set = 4, binding = 3) uniform sampler2D u_AmbientMapSampler;
layout(set = 4, binding = 4) uniform sampler2D u_MetallicMapSampler;
layout(set = 4, binding = 5) uniform sampler2D u_DisplacementMapSampler;

// This is the push constant that is exposed to Material class
// How do we decide that? The classes which are not marked by _FBY_ prefix are exposed to the Material class
layout(push_constant) uniform MeshData {
    layout(offset = 64) vec3 u_Albedo;
    float u_Roughness;
    float u_Metallic;
    float u_EmissiveFactor;

    uint  u_UseAlbedoMap, u_UseNormalMap, u_UseRoughnessMap, u_UseAmbientMap, u_UseMetallicMap, u_UseDisplacementMap;

    // Parallax occlusion mapping with the displacement map, and how deep it goes in texture coordinate units
    uint  u_EnableParallaxMapping;
    float u_ParallaxHeightScale;
};

// Globals
const mat4 g_BiasMatrix = mat4(
	0.5, 0.0, 0.0, 0.0,
	0.0, 0.5, 0.0, 0.0,
	0.0, 0.0, 1.0, 0.0,
	0.5, 0.5, 0.0, 1.0
);

struct SampledSurfaceProps {
	vec3  Albedo, Normal;
	float Roughness, Metallic, Ambient;
};

// The Sample* functions take the screen-space derivatives (dx, dy) of the undisplaced texture coordinates to select the
// mip level, as the parallax-displaced coordinates jump between neighbouring pixels along steep edges
vec3 SampleAlbedo(vec2 textureCoords, vec2 dx, vec2 dy)
{
    if (u_UseAlbedoMap == 1) return textureGrad(u_AlbedoMapSampler, textureCoords, dx, dy).xyz;
    return u_Albedo;
}

vec3 SampleNormal(vec2 textureCoords, vec2 dx, vec2 dy)
{
    if (u_UseNormalMap == 1)
	{
        vec3 rgbNormal = textureGrad(u_NormalMapSampler, textureCoords, dx, dy).rgb * 2.0f - 1.003921568627451f;
        return normalize(v_TBNMatrix * normalize(rgbNormal));
    }
    return normalize(v_Normal);
}

float SampleRoughness(vec2 textureCoords, vec2 dx, vec2 dy)
{
    if (u_UseRoughnessMap == 1) return textureGrad(u_RoughnessMapSampler, textureCoords, dx, dy).g;
    return u_Roughness;
}

float SampleAmbient(vec2 textureCoords, vec2 dx, vec2 dy)
{
    if (u_UseAmbientMap == 1) return textureGrad(u_AmbientMapSampler, textureCoords, dx, dy).x;
    return 1.0;
}

float SampleMetallic(vec2 textureCoords, vec2 dx, vec2 dy)
{
    if (u_UseMetallicMap == 1) return textureGrad(u_MetallicMapSampler, textureCoords, dx, dy).b;
    return u_Metallic;
}

float SampleDisplacement(vec2 textureCoords, vec2 dx, vec2 dy)
{
    if (u_UseDisplacementMap == 1) return textureGrad(u_DisplacementMapSampler, textureCoords, dx, dy).x;
    return 0.0;
}

vec2 VogelDiskSample(uint sampleIndex, uint sampleCount, float phi)
{
    const float goldenAngle = 2.4f;

    const float r = sqrt(sampleIndex + 0.5f) / sqrt(sampleCount);
    const float theta = sampleIndex * goldenAngle + phi;

    const float sine = sin(theta), cosine = cos(theta);
    return vec2(r * cosine, r * sine);
}

float InterleavedGradientNoise(vec2 position)
{
    vec3 magic = vec3(0.06711056f, 0.00583715f, 52.9829189f);
    return fract(magic.z * fract(dot(position, magic.xy)));
}

float Noise(vec2 position)
{
    const vec3 magic = vec3(12.9898f, 78.233f, 43758.5453123f);
    return fract(magic.z * sin(dot(position.xy, magic.xy)));
}

float TextureProj_DirectionalLight(vec4 shadowCoord, vec2 offset, uint cascadeIndex, float bias)
{
    float shadow = 1.0f;
    if (shadowCoord.z > -1.0f && shadowCoord.z < 1.0f) {
        float dist = texture(_FBY_u_ShadowMapSamplerArray, vec3(shadowCoord.st + offset, cascadeIndex)).r;
        if (shadowCoord.w > 0 && dist < shadowCoord.z - bias) {
            shadow = 0.0f;
        }
    }
    return shadow;
}

float FilterPCF_DirectionalLight(vec4 sc, uint cascadeIndex, float pixelSize, int filterSize, float bias)
{
    const ivec2 texDim = textureSize(_FBY_u_ShadowMapSamplerArray, 0).xy;
    const float dx = pixelSize / float(texDim.x);
    const float dy = pixelSize / float(texDim.y);

    float shadowFactor = 0.0f;
    for (int x = -filterSize; x <= filterSize; x++) {
        for (int y = -filterSize; y <= filterSize; y++) {
            shadowFactor += TextureProj_DirectionalLight(sc, vec2(dx * x, dy * y), cascadeIndex, bias);
        }
    }
    const int count = 4 * filterSize + 2;
    return shadowFactor / count;
}

float FilterPCFRadial_DirectionalLight(vec4 sc, uint cascadeIndex, float radius, uint sampleCount, float bias, float interleavedNoise)
{
    const float scale = 1.0f + abs(u_SceneData.CascadeDepthSplits[cascadeIndex]) / 1000.01f;
    const vec2 texelSize = scale / textureSize(_FBY_u_ShadowMapSamplerArray, 0).xy;

    float shadowFactor = 0.0f;
    for (uint i = 0; i < sampleCount; i++)
    {
        // vec2 offset = vec2(g_PoissonSamples[i]);
        vec2 offset = VogelDiskSample(i, sampleCount, interleavedNoise);

        shadowFactor += TextureProj_DirectionalLight(sc, radius * texelSize * offset, cascadeIndex, bias);
    }
    return shadowFactor / sampleCount;
}

float FilterPCFBilinear_DirectionalLight(vec4 sc, uint cascadeIndex, int kernelSize, float bias)
{
    const int scale = int(clamp(1.0f + abs(u_SceneData.CascadeDepthSplits[cascadeIndex]) / 1000.01f, 1.0f, 4.0f));
    const ivec2 resolution = textureSize(_FBY_u_ShadowMapSamplerArray, 0).xy;
    const vec2 texelSize = float(scale) / resolution;
    const float pixelSize = texelSize.x;
    // float pixelSize = CalculatePixelSize(cascadeIndex, float(resolution.x));
    // pixelSize = 2.0f / resolution.x;
    // float pixelSize = 0.5f / resolution.x;

    float shadow = 0.0;
    vec2 grad = fract(sc.xy * resolution + 0.5f);

    for (int i = -kernelSize; i <= kernelSize; i++) {
        for (int j = -kernelSize; j <= kernelSize; j++) {
            vec2 offset = vec2(i, j) * vec2(pixelSize, pixelSize);
            vec4 tmp = textureGather(_FBY_u_ShadowMapSamplerArray, vec3(sc.xy + offset, cascadeIndex));

            // Assuming texels outside the shadow map are treated as fully lit
            tmp = step(sc.z - bias, tmp);

            shadow += mix(mix(tmp.w, tmp.z, grad.x), mix(tmp.x, tmp.y, grad.x), grad.y);
        }
    }

    return shadow / float((2 * kernelSize + 1) * (2 * kernelSize + 1));
}

float PCSS_SearchWidth(float lightSize, float receiverDistance, uint cascadeIndex)
{
    return u_SceneData.DirectionalLight.LightSize * (receiverDistance + abs(u_SceneData.CascadeDepthSplits[cascadeIndex]) / 1000.0f) / receiverDistance;
}

vec2 PCSS_BlockerDistance(vec3 projCoords, float searchUV, uint cascadeIndex, float interleavedNoise, float bias)
{
    const uint blockerSearch_SampleCount = 16;

    // Perform N samples with pre-defined offset and random rotation, scale by input search size
    int blockers = 0;
    float avgBlockerDepth = 0.0f;

    const float scale = 1.0f + abs(u_SceneData.CascadeDepthSplits[cascadeIndex]) / 1000.01f;
    const vec2 texelSize = scale / textureSize(_FBY_u_ShadowMapSamplerArray, 0).xy;
    // const float pixelSize = 1.0f / textureSize(_FBY_u_ShadowMapSamplerArray, 0).x;

    for (uint i = 0; i < blockerSearch_SampleCount; i++)
    {
        // vec2 offset = vec2(g_PoissonSamples[i]) * searchUV * pixelSize;
        vec2 offset = VogelDiskSample(i, blockerSearch_SampleCount, interleavedNoise) * searchUV * texelSize;
        float randomlySampledZ = texture(_FBY_u_ShadowMapSamplerArray, vec3(projCoords.xy + offset, cascadeIndex)).r;

        if (randomlySampledZ < projCoords.z - bias)
        {
            blockers++;
            avgBlockerDepth += randomlySampledZ;
        }
    }

    avgBlockerDepth /= blockers;
    return vec2(avgBlockerDepth, blockers);
}

float PCSS_Shadow_DirectionalLight(vec4 shadowCoord, uint cascadeIndex, float interleavedNoise, float bias)
{
    float receiverDepth = shadowCoord.z;
    float searchWidth = PCSS_SearchWidth(u_SceneData.DirectionalLight.LightSize, receiverDepth, cascadeIndex);

    const vec2 blockerInfo = PCSS_BlockerDistance(shadowCoord.xyz, searchWidth, cascadeIndex, interleavedNoise, bias);

    if (blockerInfo.y == 0.0f)
       return 1.0f;

    float penumbraSize = receiverDepth - blockerInfo.x;
    if (penumbraSize == 0.0f)
        return 1.0f;

    // float softnessFallOff = 2.0f;
    // penumbraSize = 1.0 - pow(1.0 - penumbraSize, softnessFallOff);

    float filterRadius = penumbraSize * u_SceneData.DirectionalLight.LightSize;
    return FilterPCFRadial_DirectionalLight(shadowCoord, cascadeIndex, filterRadius, 16, bias, interleavedNoise);
}

/**
* Calculates the SchlickFresnel Factor
* @param v_dot_h Must be normalized
*/
vec3 SchlickFresnel(float v_dot_h, vec3 F0)
{
    return F0 + (1.0f - F0) * pow(1.0f - v_dot_h, 5.0f);
}

/**
* Calculates the SchlickFresnel Roughness Factor
* @param v_dot_h Must be normalized
*/
vec3 SchlickFresnel_Roughness(float v_dot_h, vec3 F0, float roughness)
{
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(1.0 - v_dot_h, 5.0);
}

float GeomSmith(float dp, float roughness)
{
    float k = (roughness + 1.0f) * (roughness + 1.0f) / 8.0f;
    float denom = dp * (1.0f - k) + k;
    return dp / denom;
}

float GGXDistribution(float n_dot_h, float roughness)
{
	const float clampedRoughness = max(roughness, 0.045f);
	const float alpha = clampedRoughness * clampedRoughness;
    float alpha2 = alpha * alpha;
    float d = n_dot_h * n_dot_h * (alpha2 - 1.0f) + 1.0f;
    float ggxdistrib = alpha2 / (PI * d * d);
    return ggxdistrib;
}

vec3 PrefilteredReflection(vec3 R, float roughness)
{
    const float maxLod = float(textureQueryLevels(_FBY_u_PrefilteredMap) - 1);
    return textureLod(_FBY_u_PrefilteredMap, R, roughness * maxLod).rgb;
}

vec3 PBR_CalcPixelColor(SampledSurfaceProps surfaceProps, vec3 lightDirection, vec3 lightIntensity)
{
    vec3 l = lightDirection;

    vec3 n = surfaceProps.Normal;
    vec3 v = normalize(u_SceneData.CameraPosition - v_WorldSpacePosition);
    vec3 h = normalize(v + l);

    float n_dot_h = max(dot(n, h), 0.0f);
    float v_dot_h = max(dot(v, h), 0.0f);
    float n_dot_l = max(dot(n, l), 0.0f);
    float n_dot_v = max(dot(n, v), 0.0f);

    vec3 F0 = vec3(0.04f);
    F0 = mix(F0, surfaceProps.Albedo, surfaceProps.Metallic);

    vec3 fresnelFactor = SchlickFresnel(v_dot_h, F0);
    vec3 kS = fresnelFactor;

    float specularBRDFDenominator = 4.0f * n_dot_v * n_dot_l + 0.0001f;
    vec3 specularBRDFNumerator = GGXDistribution(n_dot_h, surfaceProps.Roughness) * fresnelFactor
        * GeomSmith(n_dot_l, surfaceProps.Roughness) * GeomSmith(n_dot_v, surfaceProps.Roughness);
    vec3 specularBRDF = specularBRDFNumerator / specularBRDFDenominator;

    vec3 kD = 1.0f - kS;
    vec3 fLambert = (1.0f - surfaceProps.Metallic) * surfaceProps.Albedo;
    vec3 diffuseBRDF = kD * fLambert / PI;

    return (diffuseBRDF + specularBRDF) * lightIntensity * n_dot_l;
}

vec3 PBR_ImageBasedLighting(SampledSurfaceProps surfaceProps)
{
    vec3 N = surfaceProps.Normal;
    vec3 V = normalize(u_SceneData.CameraPosition - v_WorldSpacePosition);
    vec3 R = reflect(-V, N);

    float roughness = surfaceProps.Roughness;
    float metallic = surfaceProps.Metallic;
    vec3 albedo = surfaceProps.Albedo;

    vec2 brdf = texture(_FBY_u_BRDFLUTMap, vec2(max(dot(N, V), 0.0), roughness)).rg;
    vec3 reflection = PrefilteredReflection(R, roughness).rgb;
    vec3 irradiance = texture(_FBY_u_IrradianceMap, N).rgb;

    // I think it makes sense to multiply the reflected color and irradiance to be multiplied by `u_SceneData.SkyLightIntensity` here
    reflection *= u_SceneData.SkyLightIntensity;
    irradiance *= u_SceneData.SkyLightIntensity;

    const // Diffuse based on irradiance
    vec3 diffuse = irradiance * albedo;

    vec3 F0 = vec3(0.04f);
    F0 = mix(F0, albedo, metallic);
    vec3 F = SchlickFresnel_Roughness(max(dot(N, V), 0.0), F0, roughness);

    // Specular reflectance
    vec3 specular = reflection * (F * brdf.x + brdf.y);

    // Ambient part
    vec3 kD = 1.0 - F;
    kD *= 1.0 - metallic;

    return kD * diffuse + specular;
}

vec3 PBR_DirectionalLight(DirectionalLight light, SampledSurfaceProps surfaceProps)
{
    vec3 lightIntensity = light.Color * light.Intensity;
    vec3 l = normalize(-light.Direction);

    float shadow = 1.0f;
    if (u_SceneData.SceneRendererSettings.EnableShadows == 1)
    {
        // Get cascade index for the current fragment's view position
        uint cascadeIndex = 0;
        for (uint i = 0; i < CASCADE_COUNT - 1; i++) {
            if (v_ViewSpacePosition.z < u_SceneData.CascadeDepthSplits[i]) {
                cascadeIndex = i + 1;
            }
        }

        float bias = max(0.05f * (1.0f - dot(surfaceProps.Normal, l)), 0.002f);
        const float biasModifier = 0.5f;
        bias *= 1.0f / (abs(u_SceneData.CascadeDepthSplits[cascadeIndex]) * biasModifier);

        // Depth compare for shadowing
        vec4 shadowCoord = (g_BiasMatrix * u_SceneData.CascadeMatrices[cascadeIndex]) * vec4(v_WorldSpacePosition, 1.0f);

        if (u_SceneData.SceneRendererSettings.SoftShadows == 1) {
            float interleavedNoise = 2.0 * PI * InterleavedGradientNoise(gl_FragCoord.xy);
            shadow = PCSS_Shadow_DirectionalLight(shadowCoord / shadowCoord.w, cascadeIndex, interleavedNoise, bias);

            // shadow = FilterPCFRadial_DirectionalLight(shadowCoord / shadowCoord.w, cascadeIndex, 5.0f, 16, bias);
            // shadow = FilterPCFBilinear_DirectionalLight(shadowCoord / shadowCoord.w, cascadeIndex, 5, bias);
        }
        else {
            shadow = TextureProj_DirectionalLight(shadowCoord / shadowCoord.w, vec2(0.0), cascadeIndex, bias);
		}
    }

    return shadow * PBR_CalcPixelColor(surfaceProps, l, lightIntensity);
}

vec3 PBR_PointLight(PointLight light, SampledSurfaceProps surfaceProps)
{
    vec3 lightIntensity = light.Color * light.Intensity;

    vec3 l = vec3(0.0f);
    l = light.Position - v_WorldSpacePosition;
    float lightToPixelDistance = length(l);
    l = normalize(l);
    lightIntensity /= max(lightToPixelDistance * lightToPixelDistance, 0.01f * 0.01f);

    return PBR_CalcPixelColor(surfaceProps, l, lightIntensity);
}

vec3 PBR_SpotLight(SpotLight light, SampledSurfaceProps surfaceProps)
{
    vec3 lightIntensity = light.Color * light.Intensity;

    vec3 l = vec3(0.0f);
    l = light.Position - v_WorldSpacePosition;
    float lightToPixelDistance = length(l);
    l = normalize(l);
    lightIntensity /= max(lightToPixelDistance * lightToPixelDistance, 0.01f * 0.01f);

    float innerConeAngleCos = cos(light.InnerConeAngle);
    float outerConeAngleCos = cos(light.OuterConeAngle);

    // Calculate the intensity according to where the pixel lies within the cone
    float theta = dot(l, normalize(-light.Direction));
	float epsilon = max(innerConeAngleCos - outerConeAngleCos, 1e-4f);
    float intensity = clamp((theta - outerConeAngleCos) / epsilon, 0.0, 1.0);
    lightIntensity *= intensity;

    return PBR_CalcPixelColor(surfaceProps, l, lightIntensity);
}

vec3 PBR_TotalLight(SampledSurfaceProps surfaceProps)
{
    vec3 totalLight = vec3(0.0f);

    totalLight += PBR_DirectionalLight(u_SceneData.DirectionalLight, surfaceProps);

    for (int i = 0; i < u_SceneData.PointLightCount; i++)
        totalLight += PBR_PointLight(u_SceneData.PointLights[i], surfaceProps);

    for (int i = 0; i < u_SceneData.SpotLightCount; i++)
        totalLight += PBR_SpotLight(u_SceneData.SpotLights[i], surfaceProps);

    vec3 ambient = vec3(0.0);
    if (u_SceneData.SceneRendererSettings.SkyReflections == 1)
        ambient += PBR_ImageBasedLighting(surfaceProps) * surfaceProps.Ambient;
    else
        ambient += 0.2f * u_SceneData.SkyLightIntensity * surfaceProps.Ambient * surfaceProps.Albedo;

    return totalLight + ambient;
}

vec2 CalculateDisplacedTextureCoordsForParallaxOcclusionMapping(vec2 dx, vec2 dy) {
	const float heightScale = u_ParallaxHeightScale;

	mat3 worldToTangent = transpose(v_TBNMatrix);
	vec3 viewDir = normalize(worldToTangent * (u_SceneData.CameraPosition - v_WorldSpacePosition));
	vec2 p = viewDir.xy / viewDir.z * heightScale;

	const float minLayers = 8.0;
	const float maxLayers = 32.0;
	float numLayers = mix(maxLayers, minLayers, max(dot(vec3(0.0, 0.0, 1.0), viewDir), 0.0));  
	vec2 deltaTextureCoords = p / numLayers;

	float layerDepth = 1.0 / numLayers;
	float currLayerDepth = 0.0;

	vec2 currTextureCoords = v_TextureCoords;
	float currDisplacementMapValue = 1.0 - textureGrad(u_DisplacementMapSampler, currTextureCoords, dx, dy).r;
	float prevDisplacementMapValue = currDisplacementMapValue;

	while (currLayerDepth < currDisplacementMapValue) {
		prevDisplacementMapValue = currDisplacementMapValue;
		currTextureCoords -= deltaTextureCoords;
		currDisplacementMapValue = 1.0 - textureGrad(u_DisplacementMapSampler, currTextureCoords, dx, dy).r;
		currLayerDepth += layerDepth;
	}

	vec2 prevTextureCoords = currTextureCoords + deltaTextureCoords;
	float afterDepth = currDisplacementMapValue - currLayerDepth;
	float beforeDepth = prevDisplacementMapValue - (currLayerDepth - layerDepth);
	float weight = afterDepth / (afterDepth - beforeDepth);

	vec2 finalTextureCoords = prevTextureCoords * weight + currTextureCoords * (1.0 - weight);
	return finalTextureCoords;
}

void main()
{
	// Taken here, where every pixel of the 2x2 quad runs the same code, and from the undisplaced coordinates, which are smooth
	const vec2 dx = dFdx(v_TextureCoords), dy = dFdy(v_TextureCoords);

	const bool useParallaxMapping = u_UseDisplacementMap == 1 && u_EnableParallaxMapping == 1;
	vec2 displacedTextureCoords = useParallaxMapping ? CalculateDisplacedTextureCoordsForParallaxOcclusionMapping(dx, dy) : v_TextureCoords;

	SampledSurfaceProps surfaceProps;
	surfaceProps.Albedo = SampleAlbedo(displacedTextureCoords, dx, dy);
	surfaceProps.Normal = SampleNormal(displacedTextureCoords, dx, dy);
	surfaceProps.Roughness = SampleRoughness(displacedTextureCoords, dx, dy);
	surfaceProps.Metallic = SampleMetallic(displacedTextureCoords, dx, dy);
	surfaceProps.Ambient = SampleAmbient(displacedTextureCoords, dx, dy);

    vec3 intermediateColor = PBR_TotalLight(surfaceProps);

    // Emissive Material
    intermediateColor += surfaceProps.Albedo * u_EmissiveFactor;

    o_FragColor = vec4(intermediateColor, 1.0f);

    if (u_SceneData.SceneRendererSettings.ShowCascades == 1)
    {
        uint cascadeIndex = 0;
        for (uint i = 0; i < CASCADE_COUNT - 1; i++) {
            if (v_ViewSpacePosition.z < u_SceneData.CascadeDepthSplits[i]) {
                cascadeIndex = i + 1;
            }
        }

        switch (cascadeIndex) {
            case 0:
				o_FragColor.rgb *= vec3(1.0f, 0.25f, 0.25f);
				break;
            case 1:
				o_FragColor.rgb *= vec3(0.25f, 1.0f, 0.25f);
				break;
            case 2:
				o_FragColor.rgb *= vec3(0.25f, 0.25f, 1.0f);
				break;
            case 3:
				o_FragColor.rgb *= vec3(1.0f, 1.0f, 0.25f);
				break;
        }
    }
}
