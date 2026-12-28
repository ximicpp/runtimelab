// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Runtime.CompilerServices;
using System.Threading.Tasks;
using Xunit;

// Methods with several suspension points. The interpreter optimizes hot methods. If a method becomes hot while it is suspended, it
// must be resumed in the version that suspended it, because the optimized version saves its locals in another way.
public class OptimizeBetweenResumptions
{
    private struct Pair
    {
        public object Reference;
        public int Number;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static async Task<string> Locals(int i, string s, long l, double d)
    {
        int i2 = i * 2;
        string s2 = s + "!";
        await Task.Yield();
        Pair pair = new Pair { Reference = s2, Number = i2 };
        long l2 = l + i2;
        await Task.Yield();
        d += l2;
        await Task.Yield();
        i2 += pair.Number;
        await Task.Yield();
        return $"{i} {i2} {l} {l2} {(long)d} {s} {s2} {pair.Reference} {pair.Number}";
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static async Task<T[]> SharedGeneric<T>(T value, int count)
    {
        T[] array = new T[count];
        for (int i = 0; i < count; i++)
        {
            await Task.Yield();
            array[i] = value;
        }
        Assert.Equal(typeof(T[]), array.GetType());
        return array;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static async Task<int> Fail(int i)
    {
        await Task.Yield();
        throw new InvalidOperationException(i.ToString());
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static async Task<string> CatchAfterResumption(string s)
    {
        string result = s;
        for (int i = 0; i < 4; i++)
        {
            try
            {
                await Fail(i);
            }
            catch (InvalidOperationException e)
            {
                result += e.Message;
            }
        }
        return result;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static async ValueTask<Pair> ReturnStruct(object o, int depth)
    {
        await Task.Yield();
        if (depth == 0)
        {
            return new Pair { Reference = o, Number = 1 };
        }
        Pair pair = await ReturnStruct(o, depth - 1);
        await Task.Yield();
        pair.Number *= 2;
        return pair;
    }

    // Not interpreted in the test for the interpreter: it is compiled before the first method that DOTNET_Interpreter selects.
    [Fact]
    public static async Task TestEntryPoint()
    {
        for (int i = 0; i < 4; i++)
        {
            Assert.Equal($"{i} {i * 4} 5000000000 {5000000000 + i * 2} {5000000001 + i * 2} s s! s! {i * 2}",
                await Locals(i, "s", 5000000000, 1));
            Assert.Equal(new[] { "a", "a", "a", "a" }, await SharedGeneric("a", 4));
            Assert.Equal(new[] { typeof(int), typeof(int), typeof(int), typeof(int) }, await SharedGeneric(typeof(int), 4));
            Assert.Equal(new[] { 7, 7, 7, 7 }, await SharedGeneric(7, 4));
            Assert.Equal("s0123", await CatchAfterResumption("s"));
            Pair pair = await ReturnStruct("o", 4);
            Assert.Equal("o", pair.Reference);
            Assert.Equal(16, pair.Number);
        }
    }
}
