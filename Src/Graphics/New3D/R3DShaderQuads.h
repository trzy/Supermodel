/**
 ** Supermodel
 ** A Sega Model Series Arcade Emulator.
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 ** FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 ** more details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

#ifndef _R3DSHADERQUADS_H_
#define _R3DSHADERQUADS_H_

static const char* vertexShaderR3DQuads = R"glsl(

#version 410 core

// uniforms
uniform float	modelScale;
uniform float	nodeAlpha;
uniform float	cota;
uniform mat4	modelMat;
uniform mat4	projMat;
uniform bool	translatorMap;

// attributes
in vec4		inVertex;
in vec3		inNormal;
in vec2		inTexCoord;
in vec3		inFaceNormal;		// used to emulate r3d culling 
in float	inFixedShade;
in vec4		inColour;
in float	inTextureNP;

// outputs to geometry shader

out VS_OUT
{
	vec3	viewVertex;
	vec3	viewNormal;		// per vertex normal vector
	vec2	texCoord;
	vec4	color;
	float	fixedShade;
	float	discardPoly;	// can't have varying bool (glsl spec)
	float	LODBase;
} vs_out;

vec4 GetColour(vec4 colour)
{
	vec4 c = colour;

	if(translatorMap) {
		c.rgb *= 16.0;
	}

	c.a *= nodeAlpha;

	return c;
}

float CalcBackFace(in vec3 viewVertex)
{
	vec3 vt = viewVertex; // - vec3(0.0);
	vec3 vn = mat3(modelMat) * inFaceNormal;

	// dot product of face normal with view direction
	return dot(vt, vn);
}

void main(void)
{
	vs_out.viewVertex	= (modelMat * inVertex).xyz;
	vs_out.viewNormal	= (mat3(modelMat) / modelScale) * inNormal;
	vs_out.discardPoly	= CalcBackFace(vs_out.viewVertex);
	vs_out.color		= GetColour(inColour);
	vs_out.texCoord		= inTexCoord;
	vs_out.fixedShade	= inFixedShade;
	vs_out.LODBase		= vs_out.discardPoly * -cota * inTextureNP;
	gl_Position			= (projMat * modelMat) * inVertex;
}
)glsl";

static const char* geometryShaderR3DQuads = R"glsl(

#version 410 core

layout (lines_adjacency) in;
layout (triangle_strip, max_vertices = 4) out;

in VS_OUT
{
	vec3	viewVertex;
	vec3	viewNormal;		// per vertex normal vector
	vec2	texCoord;
	vec4	color;
	float	fixedShade;
	float	discardPoly;	// can't have varying bool (glsl spec)
	float	LODBase;
} gs_in[4];

out GS_OUT
{
	noperspective vec2 v[4];
	noperspective vec4 area;		// vec4s rather than float[4], each array element takes a whole input slot
	flat vec4 oneOverW;

	//our regular attributes
	flat vec3	viewVertex[4];
	flat vec3	viewNormal[4];		// per vertex normal vector
	flat vec2	texCoord[4];
	flat vec4	color;
	flat vec4	fixedShade;
	flat float	LODBase;
	vec4 barycentricCoords;			// w = 1: triangle (see main)

	// the emitted vertex's own attributes, interpolated by the gpu across each triangle (triangles + edge fallback)
	vec3	triViewVertex;
	vec3	triViewNormal;
	vec2	triTexCoord;
	float	triFixedShade;
} gs_out;

//a*b - c*d, computed in a stable fashion (Kahan)
float DifferenceOfProducts(float a, float b, float c, float d)
{
    precise float cd = c * d;
    precise float err = fma(-c, d, cd);
    precise float dop = fma(a, b, -cd);
    return dop + err;
}

// writes vertex i's attributes, returns its projected position
vec2 SetVertexAttribs(int i)
{
	float oneOverW			= 1.0 / gl_in[i].gl_Position.w;
	gs_out.oneOverW[i]		= oneOverW;

	// our regular vertex attribs
	gs_out.viewVertex[i]	= gs_in[i].viewVertex * oneOverW;
	gs_out.viewNormal[i]	= gs_in[i].viewNormal * oneOverW;
	gs_out.texCoord[i]		= gs_in[i].texCoord   * oneOverW;
	gs_out.fixedShade[i]	= gs_in[i].fixedShade * oneOverW;

	return gl_in[i].gl_Position.xy * oneOverW;
}

// writes vertex i's attributes for the gpu to interpolate across the emitted triangle
void SetTriAttribs(int i)
{
	gs_out.triViewVertex	= gs_in[i].viewVertex;
	gs_out.triViewNormal	= gs_in[i].viewNormal;
	gs_out.triTexCoord		= gs_in[i].texCoord;
	gs_out.triFixedShade	= gs_in[i].fixedShade;
}

void main(void)
{
	if(gs_in[0].discardPoly > 0.0) {
		return;					//emulate back face culling here (all vertices in poly have same value)
	}

	// Triangles: stored as quads with vertex 3 being a copy of vertex 2 (CNew3D::CopyVertexData), and the same transform makes both
	// positions bit-identical (not spec guaranteed though). The quad code can't handle a duplicate vertex, so emit just 0-2, flagged
	// (barycentricCoords.w) for the fragment shader's barycentric path, which is exact for it. Slot 3 must still be set
	// below: the fragment shader reads its oneOverW in the coplanar depth test, and the rest with weight 0.
	bool triangle = (gl_in[3].gl_Position == gl_in[2].gl_Position);

	// flat attributes
	gs_out.color = gs_in[0].color;
	gs_out.LODBase = gs_in[0].LODBase;

	if (triangle) {
		vec2 tv[4];
		for (int i=0; i<4; i++) {
			tv[i] = SetVertexAttribs(i);
		}
		for (int i=0; i<3; i++) {
			for (int j=0; j<4; j++) {
				gs_out.v[j] = tv[j] - tv[i];		// the corners relative to the fragment: its edges (EdgeInfo())
			}
			gs_out.barycentricCoords = vec4(i==0, i==1, i==2, 1.0);
			SetTriAttribs(i);
			gl_Position = gl_in[i].gl_Position;
			EmitVertex();
		}
		return;
	}

	vec2 v[4];

	for (int i=0; i<4; i++) {
		v[i] = SetVertexAttribs(i);
	}

	// precompute crossproducts for all vertex combinations to be looked up in loop below for area computation
	// (cross[i*4+j] for vertices i and j; a flat array because arrays of arrays would need GLSL 4.30)
	precise float cross[16];
	for (int i=0; i<4; i++)
	{
		cross[i*4+i] = 0.0;
		for (int j=i+1; j<4; j++)
			cross[i*4+j] = DifferenceOfProducts(gl_in[i].gl_Position.x, gl_in[j].gl_Position.y, gl_in[j].gl_Position.x, gl_in[i].gl_Position.y) / (gl_in[i].gl_Position.w * gl_in[j].gl_Position.w);
	}
	for (int i=1; i<4; i++)
		for (int j=0; j<i; j++)
			cross[i*4+j] = -cross[j*4+i];

	for (int i=0; i<4; i++) {
		// Mapping of polygon vertex order to triangle strip vertex order.
		//
		// Quad (lines adjacency)    Triangle strip
		// vertex order:             vertex order:
		// 
		//        1----2                 0----2
		//        |    |      ===>       |  / |
		//        |    |                 | /  |
		//        0----3                 1----3
		//
		const int reorder[4] = int[4]( 1, 0, 2, 3 );
		int ii = reorder[i];

		for (int j=0; j<4; j++) {
			gs_out.v[j] = v[j] - v[ii];
			int j_next = (j+1) % 4;
			// compute area via shoelace algorithm BUT divided by w afterwards to improve precision!
			// in addition also use Kahans algorithm to further improve precision of the 2D crossproducts
			gs_out.area[j] = cross[j*4+j_next] + cross[j_next*4+ii] + cross[ii*4+j];
		}

		const vec3 bary[4] = vec3[](
			vec3(1.0, 0.0, 0.0),
			vec3(0.0, 1.0, 0.0),
			vec3(0.0, 0.0, 1.0),
			vec3(0.0,-1.0, 0.0)		// make the last coordinate negative so we can tell the difference between the triangles
		);

		gs_out.barycentricCoords = vec4(bary[ii], 0.0);
		SetTriAttribs(ii);

		gl_Position = gl_in[ii].gl_Position;

		EmitVertex();
	}
}

)glsl";

static const char* fragmentShaderR3DQuads = R"glsl(

#version 410 core

uniform usampler2D textureBank[2];			// entire texture sheet: [0] the polygon's page, [1] the other (microtextures)

// texturing
uniform bool	textureEnabled;
uniform bool	microTexture;
uniform float	microTextureMinLOD;
uniform int		microTextureID;
uniform ivec4	baseTexInfo;		// x/y are x,y positions in the texture sheet. z/w are with and height
uniform int		baseTexType;
uniform bool	textureInverted;
uniform bool	textureAlpha;
uniform bool	alphaTest;
uniform bool	transLayer;			// the mesh's transparency layer (transLSelect)
uniform bool	transEdge;			// edge on translucency: a contour texture's edge is translucent (WriteOutputs())
uniform ivec2	textureWrapMode;

// general
uniform vec3	fogColour;
uniform vec4	spotEllipse;		// spotlight ellipse position: .x=X position (screen coordinates), .y=Y position, .z=half-width, .w=half-height)
uniform vec2	spotRange;			// spotlight Z range: .x=start (viewspace coordinates), .y=limit
uniform vec3	spotColor;			// spotlight RGB color
uniform vec3	spotFogColor;		// spotlight RGB color on fog
uniform vec3	lighting[2];		// lighting state (lighting[0] = sun direction, lighting[1].x,y = diffuse, ambient intensities from 0-1.0)
uniform bool	lightEnabled;		// lighting enabled (1.0) or luminous (0.0), drawn at full intensity
uniform bool	sunClamp;			// not used by daytona and la machine guns
uniform bool	intensityClamp;		// some games such as daytona and 
uniform bool	specularEnabled;	// specular enabled
uniform float	specularValue;		// specular coefficient
uniform float	shininess;			// specular shininess
uniform float	fogIntensity;
uniform float	fogDensity;
uniform float	fogStart;
uniform float	fogAttenuation;
uniform float	fogAmbient;
uniform bool	fixedShading;
uniform bool	smoothShading;
uniform float	layerDepthBias;		// PRO-1000: >1.0 pulls layered polys towards the viewer (reverse z)
uniform bool	step15Luminous;

// matrices (shared with vertex shader)
uniform mat4	projMat;

//interpolated inputs from geometry shader

in GS_OUT
{
	noperspective vec2 v[4];
	noperspective vec4 area;		// vec4s rather than float[4], each array element takes a whole input slot
	flat vec4 oneOverW;

	//our regular attributes
	flat vec3	viewVertex[4];
	flat vec3	viewNormal[4];		// per vertex normal vector
	flat vec2	texCoord[4];
	flat vec4	color;
	flat vec4	fixedShade;
	flat float	LODBase;
	vec4 barycentricCoords;

	// the emitted vertex's own attributes, interpolated by the gpu across each triangle (triangles + edge fallback)
	vec3	triViewVertex;
	vec3	triViewNormal;
	vec2	triTexCoord;
	float	triFixedShade;
} fs_in;

//our calculated vertex attributes from the above
vec3	fsViewVertex;
vec3	fsViewNormal;
vec2	fsTexCoord;
vec4	fsColor;
float	fsFixedShade;
float	fsLODBase;

//outputs
layout(location = 0) out vec4 out0;		// the colour
layout(location = 1) out vec4 out1;		// r = 1: a translucent pixel (see WriteOutputs())

// forward declarations (see common file)

float CalcFog();
void Step15Luminous(inout vec4 colour);
vec4 GetTextureValue();
void WriteOutputs(vec4 colour);
float Sqr(float a);
float SqrLength(vec2 a);
void ComputeSpotlight(vec4 spotEllipse, vec2 spotRange, float viewZ, out float lobeEffect, out float lobeFogEffect);

// The polygon's nearest edge, as the Real3D's anti-aliasing writes it: its
// offset from the pixel centre along x (a steep edge) or y (a shallow one), in
// pixels, if under one pixel. Returns (axis, offset): axis 0.5 = x, 1 = y, 0 = no
// edge near; offset mapped from -1..1 to 0..1. fs_in.v[] are the corners
// relative to this pixel (normalised device coordinates); ndcPerPixel converts.
vec2 EdgeInfo(vec2 ndcPerPixel)
{
	float best = 1.0;
	float axis = 0.0;
	for (int j=0; j<4; j++) {
		vec2 a = fs_in.v[j] / ndcPerPixel;
		vec2 b = fs_in.v[(j+1)%4] / ndcPerPixel;
		vec2 e = b - a;
		float len = length(e);
		if (len < 1e-4) {
			continue;					// a triangle's repeated corner
		}
		vec2 n = vec2(-e.y, e.x) / len;
		float s = dot(n, a);			// signed distance from the pixel centre to the edge's line
		bool alongX = abs(n.x) >= abs(n.y);
		float off = alongX ? s / n.x : s / n.y;
		if (abs(off) < abs(best)) {
			best = off;
			axis = alongX ? 0.5 : 1.0;
		}
	}
	return vec2(axis, clamp(best * 0.5 + 0.5, 0.0, 1.0));
}

void QuadraticInterpolation()
{
	// init interpolated vertex attributes
	fsViewVertex	= vec3(0.0);
	fsViewNormal	= vec3(0.0);
	fsTexCoord		= vec2(0.0);
	fsFixedShade	= 0.0;

	float interp_oneOverW	= 0.0;
	float uSum				= 0.0;

	const float hpFMin		= 0.00006103515625;		// half precision FLT_MIN
	bool extreme_edge		= (fs_in.barycentricCoords.w > 0.5 || fs_in.barycentricCoords.x <= hpFMin || fs_in.barycentricCoords.z <= hpFMin); // w: triangle

	// As the coordinates get closer to the poly edge the interpolated areas can approach zero which can blow up the maths leading to bad interpolation.
	// On the edge the quad interpolation is linear along that edge, which is what the gpu's triangle interpolation gives there too,
	// so in that case (and for triangles) we use the attributes the gpu interpolated, exactly as the triangle shader does.
	// This code will only get triggered in rarer corner cases

	if(extreme_edge)
	{
		fsViewVertex		= fs_in.triViewVertex;
		fsViewNormal		= fs_in.triViewNormal;
		fsTexCoord			= fs_in.triTexCoord;
		fsFixedShade		= fs_in.triFixedShade;
		interp_oneOverW		= gl_FragCoord.w;
		uSum				= 1.0;
	}
	else
	{
		float u[4];
		for (int i=0; i<4; i++)
			u[i] = length(fs_in.v[i]) * sign(fs_in.oneOverW[i]); // is w[i] negative?

		precise float t[4];
		for (int i=0; i<4; i++) {
			int i_next = (i+1)%4;
			if(fs_in.area[i]==0.0) t[i] = 0.0; // check for zero area to avoid div by zero
			else                   t[i] = fma(u[i],u[i_next], -dot(fs_in.v[i],fs_in.v[i_next])) / fs_in.area[i];
		}

		int lambdaSignCount = 0; // to discard fragments if all the weights are neither all negative nor all positive (=outside the convex/concave/crossed quad).

		for (uint i=0; i<4; i++) {
			uint i_prev = (i-1)%4;
			u[i] = (t[i_prev] + t[i]) / u[i];
			lambdaSignCount += (t[i_prev] < -t[i]) ? -1 : 1;
		}

		if (lambdaSignCount == 0) { // one can either check for == 0 or abs(...) != 4, both should(!) be equivalent (but in practice its not due to precision issues, but these cases are extremely rare)
			discard;	// fine for helper invocations too: nothing here uses derivatives (textures are read with texelFetch)
		}

		for (int i=0; i<4; i++) {
			interp_oneOverW	= fma(fs_in.oneOverW[i], u[i], interp_oneOverW);
			uSum           += u[i];
		}

		for (int i=0; i<4; i++) {
			fsViewVertex	= fma(fs_in.viewVertex[i], vec3(u[i]), fsViewVertex);
			fsViewNormal	= fma(fs_in.viewNormal[i], vec3(u[i]), fsViewNormal);
			fsTexCoord		= fma(fs_in.texCoord[i], vec2(u[i]), fsTexCoord);
			fsFixedShade	= fma(fs_in.fixedShade[i], u[i], fsFixedShade);
		}

		float inv = 1.0/interp_oneOverW;
		fsViewVertex *= inv;
		fsViewNormal *= inv;
		fsTexCoord   *= inv;
		fsFixedShade *= inv;
	}

	vec4 vertex;
	float depth;

	// dirty hack for co-planar polys that really need 100% identical values to depth test correctly
	// the reason we waste cycles and calculate depth value here is because we have run out of vertex attribs
	if(fs_in.oneOverW[0]==fs_in.oneOverW[1] && 
	   fs_in.oneOverW[1]==fs_in.oneOverW[2] && 
	   fs_in.oneOverW[2]==fs_in.oneOverW[3]) {

		fsViewVertex.z	= fs_in.viewVertex[0].z / fs_in.oneOverW[0];
		vertex			= projMat * vec4(fsViewVertex,1.0);
		depth			= vertex.z / vertex.w;
	}
	else {
		vertex.z		= projMat[2][2] * fsViewVertex.z + projMat[3][2];		// standard projMat * vertex - but just using Z components
		depth			= vertex.z * (interp_oneOverW/uSum);
	}

	fsColor			= fs_in.color;
	fsLODBase		= fs_in.LODBase;

	gl_FragDepth = depth * layerDepthBias;
}

void main()
{
	vec4 tex1Data;
	vec4 colData;
	vec4 finalData;
	vec4 fogData;

	// pixels per unit of fs_in.v (derivatives: before anything can discard)
	vec2 ndcPerPixel = vec2(abs(dFdx(fs_in.v[0].x)), abs(dFdy(fs_in.v[0].y)));

	QuadraticInterpolation();	// calculate our vertex attributes

	fogData = vec4(fogColour.rgb * fogAmbient, CalcFog());
	tex1Data = vec4(1.0, 1.0, 1.0, 1.0);

	if(textureEnabled) {
		tex1Data = GetTextureValue();
	}

	colData = fsColor;
	Step15Luminous(colData);			// no-op for step 2.0+
	finalData = tex1Data * colData;

	if (finalData.a < (1.0/32.0)) {		// basically chuck out any totally transparent pixels value = 1/16 the smallest transparency level h/w supports
		discard;
	}

	float lobeEffect;
	float lobeFogEffect;
	ComputeSpotlight(spotEllipse, spotRange, fsViewVertex.z, lobeEffect, lobeFogEffect);

	if (lightEnabled) {
		vec3   lightIntensity;
		vec3   sunVector;     // sun lighting vector (as reflecting away from vertex)
		float  sunFactor;     // sun light projection along vertex normal (0.0 to 1.0)

		// Sun angle
		sunVector = lighting[0];

		// Compute diffuse factor for sunlight
		if(fixedShading) {
			sunFactor = fsFixedShade;
		}
		else {
			sunFactor = dot(sunVector, fsViewNormal);
		}

		// Clamp ceil, fix for upscaled models without "modelScale" defined
		sunFactor = clamp(sunFactor,-1.0,1.0);

		// Optional clamping, value is allowed to be negative
		// We suspect that translucent polygons are always clamped (e.g. lasers in Daytona 2)
		if(sunClamp || finalData.a<0.999) {
			sunFactor = max(sunFactor,0.0);
		}

		// Total light intensity: sum of all components 
		lightIntensity = vec3(sunFactor*lighting[1].x + lighting[1].y);   // diffuse + ambient

		lightIntensity += spotColor*lobeEffect;

		// Upper clamp is optional, step 1.5+ games will drive brightness beyond 100%
		if(intensityClamp) {
			lightIntensity = min(lightIntensity,1.0);
		}

		finalData.rgb *= lightIntensity;

		// for now assume fixed shading doesn't work with specular
		if (specularEnabled) {

			float specularFactor;

			if (smoothShading)
			{
				// Always clamp floor to zero
				float NdotL = max(0.0, sunFactor);

				const float expIndex[4]  = float[4](8.0, 16.0, 32.0, 64.0);
				const float multIndex[4] = float[4](1.6, 1.6, 2.4, 3.2);
				float exponent = expIndex[int(shininess)];

				specularFactor = pow(NdotL, exponent);
				specularFactor *= multIndex[int(shininess)];
			}
			else
			{
				// flat shaded polys use Phong reflection model (R dot V) without any exponent or multiplier
				// V = (0.0, 0.0, 1.0) is used by Model 3 as a fast approximation, so R dot V = R.z
				vec3 R = reflect(-sunVector, fsViewNormal);
				specularFactor = max(0.0, R.z);
			}

			specularFactor *= specularValue;
			specularFactor *= lighting[1].x;

			if (colData.a < 1.0) {
				/// Specular hi-light affects translucent polygons alpha channel ///
				finalData.a = max(finalData.a, specularFactor);
			}

			finalData.rgb += specularFactor;
		}
	}

	// Final clamp: we need it for proper shading in dimmed light and dark ambients
	finalData.rgb = min(finalData.rgb, vec3(1.0));

	// Spotlight on fog
	vec3 lSpotFogColor = spotFogColor * fogAttenuation * fogColour.rgb * lobeFogEffect;

	// Fog & spotlight applied
	finalData.rgb = mix(finalData.rgb, fogData.rgb + lSpotFogColor, fogData.a);

	// Write outputs to colour buffers
	WriteOutputs(finalData);

	// an opaque pixel's edge, for the anti-aliasing (R3DFrameBuffers::Draw())
	if (out1.r < 0.5) {
		out1.gb = EdgeInfo(max(ndcPerPixel, vec2(1e-8)));
	}
}
)glsl";

#endif
