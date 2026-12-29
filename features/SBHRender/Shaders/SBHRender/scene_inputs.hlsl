// Merge the *finished* opaque scene into the private strand visibility
// buffer by hardware depth testing. Nothing here targets the game's DSV.
// Every surviving sample carries one coherent surface, including velocity.
Texture2D<float>  depth   : register(t0);
Texture2D<float4> diffuse : register(t1);
Texture2D<float4> normal  : register(t2);
Texture2D<float2> motion  : register(t3);
void OpaqueScenePS(float4 position : SV_Position,
                   out float4 colour : SV_Target0, out float2 velocity : SV_Target1,
                   out float4 normalGloss : SV_Target2, out float z : SV_Depth) {
    int3 pixel = int3(position.xy, 0);
    z = depth.Load(pixel);
    colour = diffuse.Load(pixel);
    velocity = motion.Load(pixel);
    normalGloss = normal.Load(pixel);
}
