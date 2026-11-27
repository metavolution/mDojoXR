#!/usr/bin/env python3
"""Check selected culling shader source invariants, not GPU execution."""

from pathlib import Path
import re


def function_body(source: str, name: str) -> str:
    match = re.search(r"\bbool\s+" + re.escape(name) + r"\s*\([^)]*\)\s*\{", source)
    if not match:
        raise ValueError(f"{name} definition not found")
    start = match.end()
    depth = 1
    for pos in range(start, len(source)):
        if source[pos] == "{":
            depth += 1
        elif source[pos] == "}":
            depth -= 1
            if depth == 0:
                return re.sub(r"\s+", "", source[start:pos])
    raise ValueError(f"{name} body is unclosed")


def ordered(body: str, *fragments: str) -> None:
    pos = 0
    for fragment in fragments:
        pos = body.find(fragment, pos)
        if pos < 0:
            raise ValueError(f"missing or out-of-order shader invariant: {fragment}")
        pos += len(fragment)


def check_contract(source: str) -> None:
    source = re.sub(r"//[^\n]*|/\*.*?\*/", "", source, flags=re.DOTALL)
    frustum = function_body(source, "frustumCull")
    ordered(frustum,
            "floatdistance=dot(pc.clipPlanes[i].xyz,center)+pc.clipPlanes[i].w;",
            "if(!isnan(distance)&&!isinf(distance)&&distance<-radius)"
            "{returnfalse;}", "returntrue;")

    finite = function_body(source, "finiteVec3")
    ordered(finite, "return!any(isnan(value))&&!any(isinf(value));")
    corner = function_body(source, "validClipCorner")
    ordered(corner, "returncorner.w>0.0&&!any(isnan(corner))&&!any(isinf(corner));")
    retain = function_body(source, "retainUncertainOcclusion")
    ordered(retain, "wasVisible[historyIndex]=1u;", "return!visibleLastFrame;")

    body = function_body(source, "occlusionCull")
    fallback = "returnretainUncertainOcclusion(historyIndex,visibleLastFrame);"
    clip_guard = "if(" + "||".join(f"!validClipCorner(p{i})" for i in range(8)) + "){" + fallback + "}"
    ndc_guard = "if(" + "||".join(f"!finiteVec3(p{i}.xyz)" for i in range(8)) + "){" + fallback + "}"
    ordered(body,
            "if(pc.cullMode==0u)returntrue;",
            "boolvisibleLastFrame=(wasVisible[historyIndex]!=0u);",
            "if(pc.cullMode==1u){returnvisibleLastFrame;}",
            "if(!finiteVec3(viewCenter)){" + fallback + "}",
            "if(viewCenter.z+radius>=0.0){" + fallback + "}",
            clip_guard,
            "p0.xyz/=p0.w;", "p7.xyz/=p7.w;",
            ndc_guard,
            "if(any(isnan(size))||any(isinf(size))||isnan(estimatedLod)||isinf(estimatedLod)){" + fallback + "}",
            "for(;;){",
            "if(all(lessThanEqual(last-first,ivec2(1)))||lod==lastLod)break;",
            "++lod;}",
            "if(any(greaterThan(last-first,ivec2(1)))){" + fallback + "}",
            "floatd1=texelFetch(hzbDepth,first,lod).r;",
            "floatd4=texelFetch(hzbDepth,last,lod).r;",
            "if(any(isnan(depths))||any(isinf(depths))){" + fallback + "}",
            "boolvisible=(minDepth<=hzbDepthMax);",
            "wasVisible[historyIndex]=visible?1u:0u;",
            "returnvisible&&!visibleLastFrame;")


def check_mutations(source: str) -> None:
    # Each mutation must be a real edit, and the contract must reject it.
    mutations = {
        "non-finite frustum distance": ("!isnan(distance) && !isinf(distance) && ", ""),
        "strict tangency": ("viewCenter.z + radius >= 0.0", "viewCenter.z + radius > 0.0"),
        "missing history write": ("wasVisible[historyIndex] = 1u;", "wasVisible[historyIndex] = 0u;"),
        "inverted history result": ("return !visibleLastFrame;", "return visibleLastFrame;"),
        "invalid clip corner": ("!validClipCorner(p7)", "validClipCorner(p7)"),
        "invalid NDC corner": ("!finiteVec3(p7.xyz)", "finiteVec3(p7.xyz)"),
        "invalid size": ("any(isinf(size))", "false"),
        "invalid estimated lod": ("isnan(estimatedLod)", "false"),
        "invalid HZB sample": ("any(isinf(depths))", "false"),
        "unbounded footprint fallback": ("any(greaterThan(last - first, ivec2(1)))", "false"),
        "division before clip validation": ("p0.xyz /= p0.w;", "if (!validClipCorner(p0)"),
        "sampling before size validation": ("float d1 = texelFetch(hzbDepth, first, lod).r;",
                                             "if (any(isnan(size))"),
        "depth comparison before validation": ("bool visible = (minDepth <= hzbDepthMax);",
                                                "if (any(isnan(depths))"),
    }
    for label, (old, new) in mutations.items():
        if label in {"division before clip validation", "sampling before size validation",
                     "depth comparison before validation"}:
            if new not in source or old not in source:
                raise ValueError(f"mutation fixture missing: {label}")
            mutated = source.replace(old, "", 1).replace(new, old + "\n    " + new, 1)
        else:
            if old not in source or old == new:
                raise ValueError(f"mutation fixture missing: {label}")
            mutated = source.replace(old, new, 1)
        try:
            check_contract(mutated)
        except ValueError:
            continue
        raise ValueError(f"contract failed to reject mutation: {label}")


def main() -> None:
    shader = (Path(__file__).resolve().parents[1] / "mGFX/shaders/culling.comp").read_text()
    check_contract(shader)
    check_mutations(shader)
    print("culling shader boundary source contract: OK")


if __name__ == "__main__":
    main()
