#!/usr/bin/env python3
"""Extract full-resolution pass outputs from a native RACE RenderDoc capture."""

import json
import os
import pathlib
import struct
import sys

import renderdoc as rd


def descendants(action):
    yield action
    for child in action.children:
        yield from descendants(child)


def action_contexts(actions):
    actions = list(actions)
    for index, action in enumerate(actions):
        yield action, actions[index + 1:]
        yield from action_contexts(action.children)


def pipeline_groups(action, structured):
    groups = []
    current = None
    for child in action.children:
        name = child.GetName(structured)
        if name.startswith("["):
            current = {
                "pipeline": name.strip(),
                "state_event": child.eventId,
                "draws": [],
            }
            groups.append(current)
        elif name.startswith("vkCmdDraw") and current is not None:
            current["draws"].append({
                "event": child.eventId,
                "name": name,
                "count": child.numIndices,
                "instances": child.numInstances,
                "base_vertex": child.baseVertex,
                "index_offset": child.indexOffset,
                "vertex_offset": child.vertexOffset,
                "instance_offset": child.instanceOffset,
                "indexed": bool(child.flags & rd.ActionFlags.Indexed),
            })
            current.setdefault("_draw_actions", []).append(child)
    return [group for group in groups if group["draws"]]


def vulkan_pipeline_state(controller, state):
    assembly = state.inputAssembly
    index_buffer = assembly.indexBuffer
    rasterizer = state.rasterizer
    depth = state.depthStencil
    return {
        "graphics_pipeline": int(state.graphics.pipelineResourceId),
        "shaders": {
            "vertex": {
                "resource_id": int(state.vertexShader.resourceId),
                "entry_point": state.vertexShader.entryPoint,
            },
            "fragment": {
                "resource_id": int(state.fragmentShader.resourceId),
                "entry_point": state.fragmentShader.entryPoint,
            },
        },
        "push_constants_hex": bytes(state.pushconsts).hex(),
        "input_assembly": {
            "topology": int(assembly.topology),
            "primitive_restart": assembly.primitiveRestartEnable,
            "index_buffer": {
                "resource_id": int(index_buffer.resourceId),
                "byte_offset": index_buffer.byteOffset,
                "byte_size": index_buffer.byteSize,
                "byte_stride": index_buffer.byteStride,
            },
        },
        "vertex_attributes": [{
            "location": value.location,
            "binding": value.binding,
            "format": value.format.Name(),
            "byte_offset": value.byteOffset,
        } for value in state.vertexInput.attributes],
        "vertex_bindings": [{
            "binding": index,
            "vertex_buffer_binding": value.vertexBufferBinding,
            "per_instance": value.perInstance,
            "instance_divisor": value.instanceDivisor,
        } for index, value in enumerate(state.vertexInput.bindings)],
        "vertex_buffers": [{
            "resource_id": int(value.resourceId),
            "byte_offset": value.byteOffset,
            "byte_stride": value.byteStride,
            "byte_size": value.byteSize,
        } for value in state.vertexInput.vertexBuffers],
        "rasterizer": {
            "depth_clamp": rasterizer.depthClampEnable,
            "depth_clip": rasterizer.depthClipEnable,
            "discard": rasterizer.rasterizerDiscardEnable,
            "front_ccw": rasterizer.frontCCW,
            "fill_mode": int(rasterizer.fillMode),
            "cull_mode": int(rasterizer.cullMode),
            "depth_bias_enable": rasterizer.depthBiasEnable,
            "depth_bias": rasterizer.depthBias,
            "depth_bias_clamp": rasterizer.depthBiasClamp,
            "slope_scaled_depth_bias": rasterizer.slopeScaledDepthBias,
        },
        "depth_stencil": {
            "depth_test": depth.depthTestEnable,
            "depth_write": depth.depthWriteEnable,
            "depth_bounds": depth.depthBoundsEnable,
            "depth_function": int(depth.depthFunction),
            "stencil_test": depth.stencilTestEnable,
        },
        "blend_factor": list(state.colorBlend.blendFactor),
        "blends": [{
            "enabled": value.enabled,
            "write_mask": value.writeMask,
            "color_source": int(value.colorBlend.source),
            "color_destination": int(value.colorBlend.destination),
            "color_operation": int(value.colorBlend.operation),
            "alpha_source": int(value.alphaBlend.source),
            "alpha_destination": int(value.alphaBlend.destination),
            "alpha_operation": int(value.alphaBlend.operation),
        } for value in state.colorBlend.blends],
        "viewports": [{
            "x": value.vp.x,
            "y": value.vp.y,
            "width": value.vp.width,
            "height": value.vp.height,
            "min_depth": value.vp.minDepth,
            "max_depth": value.vp.maxDepth,
            "scissor": {
                "x": value.scissor.x,
                "y": value.scissor.y,
                "width": value.scissor.width,
                "height": value.scissor.height,
                "enabled": value.scissor.enabled,
            },
        } for value in state.viewportScissor.viewportScissors],
        "descriptor_accesses": [{
            "stage": int(value.stage),
            "type": int(value.type),
            "descriptor_store": int(value.descriptorStore),
            "byte_offset": value.byteOffset,
            "byte_size": value.byteSize,
            "index": value.index,
            "array_element": value.arrayElement,
            "statically_unused": value.staticallyUnused,
        } for value in controller.GetDescriptorAccess()],
    }


def exact_buffer_data(controller, resource_id, byte_offset, byte_size):
    data = bytes(controller.GetBufferData(resource_id, byte_offset, byte_size))
    if len(data) != byte_size:
        raise RuntimeError(
            f"RenderDoc returned {len(data)} of {byte_size} requested buffer bytes")
    return data


def extract_draw_inputs(controller, action, state, output_prefix):
    result = {"index_buffer": None, "vertex_buffers": []}
    if action.flags & rd.ActionFlags.Indexed:
        index_buffer = state.inputAssembly.indexBuffer
        index_stride = index_buffer.byteStride
        if index_stride not in (1, 2, 4):
            raise RuntimeError(f"unsupported native index stride {index_stride}")
        index_offset = index_buffer.byteOffset + action.indexOffset * index_stride
        index_size = action.numIndices * index_stride
        index_data = exact_buffer_data(
            controller, index_buffer.resourceId, index_offset, index_size)
        format_character = {1: "B", 2: "H", 4: "I"}[index_stride]
        indices = list(struct.unpack(
            f"<{action.numIndices}{format_character}", index_data))
        referenced_vertices = [index + action.baseVertex for index in indices]
        if min(referenced_vertices) < 0:
            raise RuntimeError("selected draw references a negative vertex")
        first_vertex = min(referenced_vertices)
        last_vertex = max(referenced_vertices)
        index_output = output_prefix.with_name(
            output_prefix.name + "-index.bin")
        index_output.write_bytes(index_data)
        result["index_buffer"] = {
            "resource_id": int(index_buffer.resourceId),
            "byte_offset": index_offset,
            "byte_stride": index_stride,
            "byte_size": index_size,
            "indices": indices,
            "output": str(index_output),
        }
    else:
        if action.numIndices <= 0 or action.vertexOffset < 0:
            raise RuntimeError("selected non-indexed draw has no valid vertices")
        first_vertex = action.vertexOffset
        last_vertex = first_vertex + action.numIndices - 1
    used_bindings = {attribute.binding for attribute in state.vertexInput.attributes}
    bindings = {
        index: binding for index, binding in enumerate(state.vertexInput.bindings)
        if index in used_bindings
    }
    for binding_index in sorted(used_bindings):
        binding = bindings[binding_index]
        if binding.perInstance:
            raise RuntimeError("selected draw-input pipeline uses instanced vertex data")
        vertex_buffer = state.vertexInput.vertexBuffers[binding.vertexBufferBinding]
        byte_offset = vertex_buffer.byteOffset + first_vertex * vertex_buffer.byteStride
        byte_size = (last_vertex - first_vertex + 1) * vertex_buffer.byteStride
        vertex_data = exact_buffer_data(
            controller, vertex_buffer.resourceId, byte_offset, byte_size)
        vertex_output = output_prefix.with_name(
            output_prefix.name + f"-vertex-{binding_index}.bin")
        vertex_output.write_bytes(vertex_data)
        result["vertex_buffers"].append({
            "binding": binding_index,
            "resource_id": int(vertex_buffer.resourceId),
            "byte_offset": byte_offset,
            "byte_stride": vertex_buffer.byteStride,
            "byte_size": byte_size,
            "first_vertex": first_vertex,
            "vertex_count": last_vertex - first_vertex + 1,
            "output": str(vertex_output),
        })
    # Buffer files contain only the referenced window, not the original GPU
    # allocation. Preserve the native indices and publish the corresponding
    # local draw origin so replay does not fetch beyond the extracted vertices.
    result["replay_draw"] = {
        "indexed": bool(action.flags & rd.ActionFlags.Indexed),
        "count": action.numIndices,
        "instances": action.numInstances,
        "base_vertex": (action.baseVertex - first_vertex
                        if action.flags & rd.ActionFlags.Indexed else 0),
        "index_offset": 0,
        "vertex_offset": 0,
        "instance_offset": action.instanceOffset,
    }
    return result


def descriptor_range(access):
    result = rd.DescriptorRange()
    result.offset = access.byteOffset
    result.descriptorSize = access.byteSize
    result.count = 1
    result.type = access.type
    return result


def sampler_state(sampler):
    return {
        "type": int(sampler.type),
        "resource_id": int(sampler.object),
        "address_u": int(sampler.addressU),
        "address_v": int(sampler.addressV),
        "address_w": int(sampler.addressW),
        "compare_function": int(sampler.compareFunction),
        "filter": {
            "minify": int(sampler.filter.minify),
            "magnify": int(sampler.filter.magnify),
            "mip": int(sampler.filter.mip),
            "function": int(sampler.filter.filter),
        },
        "max_anisotropy": sampler.maxAnisotropy,
        "min_lod": sampler.minLOD,
        "max_lod": sampler.maxLOD,
        "mip_bias": sampler.mipBias,
        "unnormalized": sampler.unnormalized,
        "seamless_cubemaps": sampler.seamlessCubemaps,
        "creation_time_constant": sampler.creationTimeConstant,
    }


def extract_draw_descriptors(controller, textures, output_prefix):
    records = []
    seen = set()
    for access_index, access in enumerate(controller.GetDescriptorAccess()):
        identity = (
            int(access.stage), int(access.type), int(access.descriptorStore),
            access.byteOffset, access.byteSize,
        )
        if identity in seen:
            continue
        seen.add(identity)
        query_range = descriptor_range(access)
        descriptors = controller.GetDescriptors(
            access.descriptorStore, [query_range])
        if len(descriptors) != 1:
            raise RuntimeError("RenderDoc did not return one requested descriptor")
        descriptor = descriptors[0]
        record = {
            "stage": int(access.stage),
            "type": int(access.type),
            "descriptor_store": int(access.descriptorStore),
            "byte_offset": access.byteOffset,
            "byte_size": access.byteSize,
            "index": access.index,
            "array_element": access.arrayElement,
            "descriptor": {
                "type": int(descriptor.type),
                "flags": int(descriptor.flags),
                "format": descriptor.format.Name(),
                "resource_id": int(descriptor.resource),
                "secondary_resource_id": int(descriptor.secondary),
                "view_resource_id": int(descriptor.view),
                "byte_offset": descriptor.byteOffset,
                "byte_size": descriptor.byteSize,
                "first_slice": descriptor.firstSlice,
                "slice_count": descriptor.numSlices,
                "first_mip": descriptor.firstMip,
                "mip_count": descriptor.numMips,
                "texture_type": int(descriptor.textureType),
            },
        }
        if access.type in (rd.DescriptorType.Sampler,
                           rd.DescriptorType.ImageSampler):
            samplers = controller.GetSamplerDescriptors(
                access.descriptorStore, [query_range])
            if len(samplers) != 1:
                raise RuntimeError("RenderDoc did not return one requested sampler")
            record["sampler"] = sampler_state(samplers[0])

        texture = textures.get(int(descriptor.resource))
        if texture is not None:
            if texture.arraysize != 1 or texture.depth != 1 or texture.msSamp != 1:
                raise RuntimeError(
                    "selected draw texture requires array/depth/sample extraction")
            texture_record = {
                "resource_id": int(texture.resourceId),
                "width": texture.width,
                "height": texture.height,
                "depth": texture.depth,
                "array_size": texture.arraysize,
                "samples": texture.msSamp,
                "mips": texture.mips,
                "format": texture.format.Name(),
                "subresources": [],
            }
            for mip in range(texture.mips):
                subresource = rd.Subresource()
                subresource.mip = mip
                subresource.slice = 0
                subresource.sample = 0
                data = bytes(controller.GetTextureData(
                    texture.resourceId, subresource))
                texture_output = output_prefix.with_name(
                    output_prefix.name +
                    f"-descriptor-{access_index:02d}-mip-{mip:02d}.bin")
                texture_output.write_bytes(data)
                texture_record["subresources"].append({
                    "mip": mip,
                    "byte_size": len(data),
                    "output": str(texture_output),
                })
            record["texture"] = texture_record
        records.append(record)
    return records


def main() -> int:
    capture_path = pathlib.Path(os.environ["FOREVERVIEWER_RENDERDOC_CAPTURE_PATH"])
    output_path = pathlib.Path(os.environ["FOREVERVIEWER_RENDERDOC_PASSES_PATH"])
    width = int(os.environ["FOREVERVIEWER_RENDERDOC_WIDTH"])
    height = int(os.environ["FOREVERVIEWER_RENDERDOC_HEIGHT"])
    draw_input_pipelines = set(json.loads(
        os.environ["FOREVERVIEWER_RENDERDOC_DRAW_INPUT_PIPELINES"]))

    rd.InitialiseReplay(rd.GlobalEnvironment(), [])
    capture = rd.OpenCaptureFile()
    controller = None
    try:
        result = capture.OpenFile(str(capture_path), "", None)
        if result != rd.ResultCode.Succeeded:
            raise RuntimeError(f"cannot open RenderDoc capture: {result}")
        result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
        if result != rd.ResultCode.Succeeded:
            raise RuntimeError(f"cannot replay RenderDoc capture: {result}")

        textures = {
            int(texture.resourceId): texture
            for texture in controller.GetTextures()
        }
        structured = controller.GetStructuredFile()
        extracted = []
        for action, following_siblings in action_contexts(controller.GetRootActions()):
            name = action.GetName(structured)
            if "pass " not in name and "Swapchain blit" not in name:
                continue
            nested_actions = list(descendants(action))
            end_actions = [
                nested for nested in nested_actions
                if nested.GetName(structured).startswith("vkCmdEndRendering")
            ]
            if not end_actions and "Swapchain blit" in name:
                end_actions = [
                    sibling for sibling in following_siblings
                    if sibling.GetName(structured).startswith("vkCmdEndRendering")
                ][:1]
            if not end_actions:
                continue
            end_event = max(nested.eventId for nested in end_actions)
            outputs = {
                int(resource)
                for nested in nested_actions for resource in nested.outputs
                if int(resource) != 0
            }
            for resource_id in sorted(outputs):
                texture = textures.get(resource_id)
                if texture is None or texture.width != width or texture.height != height:
                    continue
                controller.SetFrameEvent(end_event, True)
                destination = output_path.parent / (
                    f"renderdoc-full-pass-{len(extracted):02d}.png")
                save = rd.TextureSave()
                save.resourceId = texture.resourceId
                save.destType = rd.FileType.PNG
                save.mip = 0
                result = controller.SaveTexture(save, str(destination))
                if result != rd.ResultCode.Succeeded:
                    raise RuntimeError(
                        f"cannot save RenderDoc texture {resource_id}: {result}")
                pass_index = len(extracted)
                groups = pipeline_groups(action, structured)
                for group_index, group in enumerate(groups):
                    draw_actions = group.pop("_draw_actions")
                    group["first_draw_event"] = group["draws"][0]["event"]
                    group["last_draw_event"] = group["draws"][-1]["event"]
                    controller.SetFrameEvent(group["last_draw_event"], True)
                    group_output = output_path.parent / (
                        f"renderdoc-full-pass-{pass_index:02d}-group-"
                        f"{group_index:02d}.png")
                    result = controller.SaveTexture(save, str(group_output))
                    if result != rd.ResultCode.Succeeded:
                        raise RuntimeError(
                            f"cannot save RenderDoc pipeline group: {result}")
                    group["output"] = str(group_output)
                    state = controller.GetVulkanPipelineState()
                    group["pipeline_state"] = vulkan_pipeline_state(controller, state)
                    if group["pipeline"] in draw_input_pipelines:
                        for draw_index, (draw, draw_action) in enumerate(
                                zip(group["draws"], draw_actions)):
                            controller.SetFrameEvent(draw["event"], True)
                            draw["input_buffers"] = extract_draw_inputs(
                                controller, draw_action,
                                controller.GetVulkanPipelineState(),
                                output_path.parent / (
                                    f"renderdoc-full-pass-{pass_index:02d}-group-"
                                    f"{group_index:02d}-draw-{draw_index:02d}"),
                            )
                            draw["descriptors"] = extract_draw_descriptors(
                                controller, textures,
                                output_path.parent / (
                                    f"renderdoc-full-pass-{pass_index:02d}-group-"
                                    f"{group_index:02d}-draw-{draw_index:02d}"),
                            )
                extracted.append({
                    "name": name,
                    "begin_event": action.eventId,
                    "end_event": end_event,
                    "resource_id": resource_id,
                    "width": texture.width,
                    "height": texture.height,
                    "format": texture.format.Name(),
                    "samples": texture.msSamp,
                    "mips": texture.mips,
                    "array_size": texture.arraysize,
                    "output": str(destination),
                    "pipeline_groups": groups,
                })
        if not extracted:
            raise RuntimeError("capture has no full-resolution color pass outputs")
        output_path.write_text(
            json.dumps({"schema_version": 1, "passes": extracted},
                       indent=2, sort_keys=True) + "\n",
            encoding="utf-8",
        )
        return 0
    finally:
        if controller is not None:
            controller.Shutdown()
        capture.Shutdown()
        rd.ShutdownReplay()


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as error:
        print(f"RenderDoc RACE extraction: {error}", file=sys.stderr)
        raise SystemExit(1)
