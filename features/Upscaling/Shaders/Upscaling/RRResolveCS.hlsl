Texture2D<float4> Reconstructed : register(t0);
RWTexture2D<float4> Upscaled : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 p : SV_DispatchThreadID)
{
	uint width, height;
	Upscaled.GetDimensions(width, height);
	if (p.x < width && p.y < height)
		Upscaled[p.xy] = Reconstructed[p.xy];
}
