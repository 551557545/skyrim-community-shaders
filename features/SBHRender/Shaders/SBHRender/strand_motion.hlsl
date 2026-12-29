// The same strand sample as the last visible draw, including physics,
// shape and the screen-facing edge of the ribbon.
cbuffer PreviousStrand : register(b10) {
    float4 previousX, previousY, previousZ, previousOrigin;
    float4 history; // x: prior geometry valid, y: fog constants present
}

float3 oldWorldPoint(float3 p) {
    float3 rotated=previousX.xyz*p.x+previousY.xyz*p.y+previousZ.xyz*p.z;
    return (previousOrigin.xyz-previousCameraOffset.xyz)+rotated*previousOrigin.w;
}
float3 oldLocalRow(float3 v) {
    return float3(dot(v,previousX.xyz),dot(v,previousY.xyz),dot(v,previousZ.xyz));
}
float3 oldStrandView(float3 p) {
    float4 q=mul(nativePrevious,float4(oldWorldPoint(p),1));
    float3 x=oldLocalRow(nativePrevious[0].xyz);
    float3 y=oldLocalRow(nativePrevious[1].xyz);
    float3 w=oldLocalRow(nativePrevious[3].xyz);
    float3 ray=cross(x*q.w-w*q.x,y*q.w-w*q.y);
    return safeUnit(ray)*(dot(ray,w)>0?-1.:1.);
}
// Keep the previous point even if it went behind the camera. The velocity
// pass needs its true projection to reject an invalid history sample.
float4 previousPoint(float3 old,float4 relative) {
    if(history.x>.5)return float4(oldWorldPoint(old),1);
    return float4(relative.xyz+(cameraOffset.xyz-previousCameraOffset.xyz),1);
}
