// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Runtime.InteropServices;

internal static unsafe class ReversePInvokeChild
{
    [UnmanagedCallersOnly]
    private static int Add(int a, int b) => a * 10 + b;

    [UnmanagedCallersOnly]
    private static void Throw(int x)
    {
        if (x > 0)
        {
            throw new InvalidOperationException("from UCO");
        }
    }

    private static void Main()
    {
        int sum = 0;
        for (int i = 0; i < 5; i++)
        {
            sum += ((delegate* unmanaged<int, int, int>)&Add)(i, 3);
        }
        Console.WriteLine($"sum {sum}");

        try
        {
            for (int i = -32; i <= 1; i++)
            {
                ((delegate* unmanaged<int, void>)&Throw)(i);
            }
        }
        catch (Exception ex)
        {
            Console.WriteLine($"CAUGHT {ex}");
        }
    }
}
