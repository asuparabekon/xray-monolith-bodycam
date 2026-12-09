#define CL_TARGET_OPENCL_VERSION 120
#include <CL/cl.h>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

static void check(cl_int status)
{
	if (status != CL_SUCCESS)
		throw std::runtime_error("OpenCL error " + std::to_string(status));
}
static void require(bool condition, const char* message)
{
	if (!condition)
		throw std::runtime_error(message);
}
struct Device
{
	cl_context context = nullptr;
	cl_command_queue queue = nullptr;
	cl_program program = nullptr;
	std::vector<cl_mem> buffers;
	std::vector<cl_kernel> kernels;
	~Device()
	{
		for (auto kernel : kernels) clReleaseKernel(kernel);
		for (auto buffer : buffers) clReleaseMemObject(buffer);
		if (program) clReleaseProgram(program);
		if (queue) clReleaseCommandQueue(queue);
		if (context) clReleaseContext(context);
	}
	bool open(const char* path)
	{
		cl_uint count = 0;
		check(clGetPlatformIDs(0, nullptr, &count));
		std::vector<cl_platform_id> platforms(count);
		check(clGetPlatformIDs(count, platforms.data(), nullptr));
		cl_device_id device = nullptr;
		for (auto platform : platforms)
		{
			auto status = clGetDeviceIDs(platform, CL_DEVICE_TYPE_GPU, 1, &device, nullptr);
			if (status == CL_SUCCESS) break;
			if (status != CL_DEVICE_NOT_FOUND) check(status);
		}
		if (!device) return false;
		cl_int status;
		context = clCreateContext(nullptr, 1, &device, nullptr, nullptr, &status);
		check(status);
		queue = clCreateCommandQueue(context, device, 0, &status);
		check(status);
		std::ifstream file(path);
		require(bool(file), "cannot read reflection kernel");
		std::string source((std::istreambuf_iterator<char>(file)), {});
		const char* text = source.c_str();
		size_t size = source.size();
		program = clCreateProgramWithSource(context, 1, &text, &size, &status);
		check(status);
		status = clBuildProgram(program, 1, &device, "", nullptr, nullptr);
		if (status != CL_SUCCESS)
		{
			size_t size = 0;
			clGetProgramBuildInfo(program, device, CL_PROGRAM_BUILD_LOG, 0, nullptr, &size);
			std::vector<char> log(size + 1, 0);
			clGetProgramBuildInfo(program, device, CL_PROGRAM_BUILD_LOG, size, log.data(), nullptr);
			std::fprintf(stderr, "%s\n", log.data());
			check(status);
		}
		return true;
	}
	cl_kernel kernel(const char* name)
	{
		cl_int status;
		auto result = clCreateKernel(program, name, &status);
		check(status);
		kernels.push_back(result);
		return result;
	}
	template<class T> cl_mem buffer(std::vector<T>& data)
	{
		cl_int status;
		auto result = clCreateBuffer(context, CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR,
			data.size() * sizeof(T), data.data(), &status);
		check(status);
		buffers.push_back(result);
		return result;
	}
	template<class T> void read(cl_mem buffer, std::vector<T>& data)
	{
		check(clEnqueueReadBuffer(queue, buffer, CL_TRUE, 0, data.size() * sizeof(T),
			data.data(), 0, nullptr, nullptr));
	}
};
template<class T> static void argument(cl_kernel kernel, cl_uint index, const T& value)
{
	check(clSetKernelArg(kernel, index, sizeof(T), &value));
}
static void histogram(Device& device)
{
	auto kernel = device.kernel("gatherEnergyField");
	std::vector<cl_float4> rays(256);
	std::vector<cl_int> occluded(256, 0), energy(3 * 256, 0);
	std::vector<cl_float> sh(256, 1);
	const int bins[] = {20, 127, 200, 260};
	for (int i = 0; i < 4; ++i)
	{
		rays[i].s[0] = rays[i].s[1] = rays[i].s[2] = 1;
		rays[i].s[3] = (bins[i] + .25f) * .01f;
		occluded[i] = -1;
	}
	auto input = device.buffer(rays), visibility = device.buffer(occluded);
	auto coefficients = device.buffer(sh), output = device.buffer(energy);
	argument(kernel, 0, 100.f);
	argument(kernel, 1, input);
	argument(kernel, 2, cl_uint(0));
	argument(kernel, 3, visibility);
	argument(kernel, 4, coefficients);
	argument(kernel, 5, output);
	size_t global[] = {256, 3, 1}, local[] = {256, 1, 1};
	check(clEnqueueNDRangeKernel(device.queue, kernel, 3, nullptr, global, local, 0, nullptr, nullptr));
	device.read(output, energy);
	for (int band = 0; band < 3; ++band)
		for (int bin = 0; bin < 256; ++bin)
		{
			int expected = (bin == 20 || bin == 127 || bin == 200) ? 100 : 0;
			require(energy[band * 256 + bin] == expected, "histogram lost or misplaced an arrival");
		}
	puts("HISTOGRAM_PASS: late arrivals retained; out-of-range arrival excluded");
}
struct Coordinates { cl_float4 right, up, ahead, origin; };
struct Ray { cl_float4 origin, direction; cl_int2 extra, padding; };
struct Hit { cl_int shape, primitive, padding0, padding1; cl_float4 uvwt; };
static_assert(sizeof(Coordinates) == 64 && sizeof(Ray) == 48 && sizeof(Hit) == 32, "kernel ABI");
static void independentProbes(Device& device)
{
	auto kernel = device.kernel("sphereOcclusion");
	std::vector<Coordinates> listeners(2);
	listeners[1].origin.s[0] = 10;
	auto sources = listeners;
	std::vector<Ray> rays(4);
	std::vector<Hit> hits(4);
	const float origins[] = {-1, 1, 9, 11};
	for (int i = 0; i < 4; ++i)
	{
		rays[i].origin.s[0] = origins[i];
		rays[i].direction.s[0] = 1;
		rays[i].extra.s[1] = 1;
		hits[i].primitive = 0;
		hits[i].uvwt.s[3] = i % 2 == 0 ? 2.f : 20.f;
	}
	auto sourceBuffer = device.buffer(sources), listenerBuffer = device.buffer(listeners);
	auto rayBuffer = device.buffer(rays), hitBuffer = device.buffer(hits);
	argument(kernel, 0, cl_uint(2));
	argument(kernel, 1, sourceBuffer);
	argument(kernel, 2, cl_uint(2));
	argument(kernel, 3, listenerBuffer);
	argument(kernel, 4, rayBuffer);
	argument(kernel, 5, hitBuffer);
	size_t count = rays.size();
	check(clEnqueueNDRangeKernel(device.queue, kernel, 1, nullptr, &count, nullptr, 0, nullptr, nullptr));
	device.read(rayBuffer, rays);
	device.read(hitBuffer, hits);
	for (int i = 0; i < 4; ++i)
	{
		bool survives = i % 2 != 0;
		require(bool(rays[i].extra.s[1]) == survives, "probe ray terminated by another probe or skipped");
		require((hits[i].primitive >= 0) == survives, "hit status disagrees with ray termination");
	}
	puts("BATCH_ISOLATION_PASS: each probe terminates only its own rays");
}
int main(int argc, char** argv)
try
{
	require(argc == 2, "usage: opencl_bake REFLECTION_KERNEL.cl");
	Device device;
	if (!device.open(argv[1])) return 77;
	histogram(device);
	independentProbes(device);
	return 0;
}
catch (const std::exception& error)
{
	std::fprintf(stderr, "%s\n", error.what());
	return 1;
}
